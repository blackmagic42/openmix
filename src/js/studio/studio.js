// OpenMix STUDIO: the built-in composition workspace (STUDIO button of the top
// bar). The ARRANGEMENT is at the centre (playlist.js: clips of patterns on
// tracks along the timeline); around it: a toolbar (transport, pattern / song
// mode, position, tempo, tools, snap, swing, undo), a browser on the left
// (patterns, instruments to add), and a dock at the bottom with the channel
// rack or the piano roll (pianoroll.js) next to the selected channel's
// instrument (the built-in synth's patch, or the sample's options).
// Keyboard-first: see SHORTCUTS and the built-in help (F1).
//
// In the decks view the Studio has a lane under the waveforms, shown while it
// plays (or pinned): what loops, scrolling past the decks' playhead at their
// time scale, to line it up by eye. It never changes the height of that area.
//
// Everything plays in the native engine, locked to the MASTER deck's tempo and
// bar (free tempo when no deck plays): this file edits the project
// (project.js) and hands the engine what to play (engine.seq). With the Web
// engine the Studio opens and edits, but stays silent and says why.

import { t } from '../i18n.js';
import { KIT_SOUNDS, buildKit } from '../seq-kit.js';
import { PianoRoll } from './pianoroll.js';
import { Playlist } from './playlist.js';
import { SampleEditor } from './sample-editor.js';
import { DEFAULT_EDIT, isIdentity, renderSample, editRange } from './sample.js';
import { icon, iconButton, setIcon, segmented, knob, numberDrag } from './controls.js';
import {
  TPB, STEP, BAR, MAX_CHANNELS, CHANNEL_COLORS, PRESET_IDS, presetPatch, sampleChannel, synthChannel, newPattern,
  loadProject, saveProject, sanitizeProject, effectiveMute, flattenPattern, flattenSong, removeChannel, removePattern,
  patternColor
} from './project.js';

const SNAPS = [[BAR, '1'], [TPB, '1/4'], [TPB / 2, '1/8'], [STEP, '1/16'], [STEP / 2, '1/32'], [TPB / 3, '1/8T'], [TPB / 6, '1/16T'], [1, 'off']];
const SONG_SNAPS = [[4 * BAR, '4'], [BAR, '1'], [TPB, '1/4'], [STEP, '1/16'], [1, 'off']];
const LOOP_BEATS = [4, 8, 16, 32];
const TOOLS = [['draw', 'pencil', 'P'], ['paint', 'brush', 'B'], ['slice', 'scissors', 'C'], ['delete', 'eraser', 'D'], ['select', 'select', 'E'], ['mute', 'mute', 'T']];
const WAVES = ['saw', 'square', 'triangle', 'sine'];
// The synth's panel: sections of [field, min, max, options]
const SYNTH_UI = [
  ['osc1', [['wave1', 'wave'], ['sub', 0, 1]]],
  ['osc2', [['wave2', 'wave'], ['mix2', 0, 1], ['octave2', -2, 2, { step: 1, bipolar: true }], ['detune', -50, 50, { bipolar: true }]]],
  ['filter', [['cutoff', 40, 18000, { log: true }], ['resonance', 0, 0.95], ['envAmount', -4, 5, { bipolar: true }], ['keyTrack', 0, 1]]],
  ['fenv', [['fAttack', 0.001, 2, { log: true }], ['fDecay', 0.01, 3, { log: true }], ['fSustain', 0, 1]]],
  ['amp', [['attack', 0.001, 2, { log: true }], ['decay', 0.01, 3, { log: true }], ['sustain', 0, 1], ['release', 0.01, 3, { log: true }]]],
  ['out', [['gain', 0, 1.5], ['mono', 'check']]]
];
// Keyboard shortcuts shown by the help (the editors' own keys are in their files): [keys, i18n id]
const SHORTCUTS = [
  ['Space', 'play'], ['Home', 'home'], ['L', 'mode'], ['Tab', 'tab'], ['F5', 'arr'], ['F6', 'rack'], ['F7', 'roll'], ['F8', 'browser'],
  ['F4', 'newpat'], ['+ / −', 'patnav'], ['P', 'draw'], ['B', 'paint'], ['C', 'slice'], ['D', 'delete'], ['E', 'select'], ['T', 'mute'],
  ['Ctrl+Z', 'undo'], ['Ctrl+Y / Ctrl+Shift+Z', 'redo'], ['Ctrl+S', 'save'], ['Del', 'del'], ['Ctrl+A', 'all'], ['Ctrl+C / X / V', 'clip'],
  ['Ctrl+D / Ctrl+B', 'dup'], ['Ctrl+Q / Ctrl+U', 'quant'], ['Ctrl+E', 'split'], ['Ctrl+L', 'loopsel'], ['0', 'mute0'],
  ['F9', 'sample'], ['← → ↑ ↓', 'arrows'], ['Shift / Ctrl + ↑ ↓', 'octave'], ['Alt', 'nosnap'], ['Ctrl + wheel', 'zoom'], ['Shift + wheel', 'scrollx'], ['F1', 'help']
];

const el = (tag, cls, text) => {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text != null) e.textContent = text;
  return e;
};
const select = (items, value, onChange, title) => {
  const s = el('select', 'sx-select');
  for (const [v, label] of items) {
    const o = el('option', null, label);
    o.value = String(v);
    s.appendChild(o);
  }
  s.value = String(value);
  if (title) s.title = title;
  s.addEventListener('change', () => onChange(s.value));
  return s;
};

/**
 * engine: the audio engine (engine.seq exists with the native engine);
 * samplerBank: app.js's pads; flashStatus: the status line; getMasterBpm():
 * the master deck's heard BPM (0 = none); getWaveWindow(): seconds shown by
 * the decks' waveforms.
 */
export function initStudio({ engine, samplerBank, flashStatus, getMasterBpm, getWaveWindow }) {
  const root = document.getElementById('studio');
  const openBtn = document.getElementById('btn-studio');
  const wavesEl = document.getElementById('waves');
  if (!root || !openBtn) return null;
  const seq = engine.seq || null;
  const kitName = (id) => t(`seq_kit_${id}`);
  const presetName = (id) => t(`studio_preset_${id}`);
  let project = loadProject(kitName, presetName);
  let selected = 0;        // channel shown in the piano roll and the instrument panel
  let rackBar = 0;         // bar shown by the rack's step buttons
  let tool = 'draw';
  let dockTab = 'rack';    // 'rack' | 'roll' | 'sample'
  let kit = null;
  let flat = null;         // what the engine plays
  let laneNotes = [];      // its loop region, for the decks' lane: [tick in the region, dur, channel, velocity]
  let laneLen = BAR;
  const undo = [];
  const redo = [];
  let snapshot = JSON.stringify(project);
  let saveTimer = 0;
  let seqTimer = 0;
  let laneDirty = true;
  let syncedChannels = MAX_CHANNELS;   // channels the engine may still hold (everything at first)

  const pattern = () => project.patterns[project.current];
  const ready = () => !!(seq && seq.available);
  const colors = () => project.channels.map((c) => c.color);
  const songMode = () => project.mode === 'song';

  const baseName = (path) => String(path).replace(/^.*[\\/]/, '').replace(/\.[^.]+$/, '');
  const fileSources = new Map();   // path -> AudioBuffer, a promise while it loads, null when it failed
  const rendered = new Map();      // adjusted sounds handed to the engine (a small cache)

  // The untouched sound of a sample channel (null while a file loads, or when it is missing).
  function sourceOf(sound) {
    if (!sound) return null;
    const i = sound.indexOf(':');
    const kind = sound.slice(0, i), id = sound.slice(i + 1);
    if (kind === 'kit') {
      if (!kit) kit = buildKit();
      return kit[id] || null;
    }
    if (kind === 'pad') {
      const pad = samplerBank[Number(id)];
      return pad ? pad.buffer : null;
    }
    if (kind === 'file') {
      const v = fileSources.get(id);
      if (v === undefined) loadFile(id);
      return v && typeof v.then !== 'function' ? v : null;
    }
    return null;
  }

  // Reads and decodes an audio file (any format the app plays), then gives its channels their sound.
  async function loadFile(path) {
    const loading = (async () => {
      const raw = await window.api.readFile(path);
      if (!raw) throw new Error('unreadable');
      return engine.ctx.decodeAudioData(raw.buffer.slice(raw.byteOffset, raw.byteOffset + raw.byteLength));
    })();
    fileSources.set(path, loading);
    try {
      fileSources.set(path, await loading);
    } catch {
      fileSources.set(path, null);
      flashStatus(t('studio_file_failed', { name: baseName(path) }));
    }
    project.channels.forEach((c, i) => { if (c.kind === 'sample' && c.sound === `file:${path}`) syncChannel(i); });
    const cur = project.channels[selected];
    if (cur && cur.sound === `file:${path}`) showSample();
  }

  // The sound of a sample channel as the engine plays it: its source, adjusted (sample.js).
  function bufferOf(c) {
    const src = sourceOf(c.sound);
    if (!src) return null;
    const edit = c.edit || DEFAULT_EDIT;
    if (isIdentity(edit)) return src;
    const key = `${c.sound}|${src.length}|${JSON.stringify(edit)}`;
    let buf = rendered.get(key);
    if (!buf) {
      buf = renderSample(src, edit);
      rendered.set(key, buf);
      if (rendered.size > 24) rendered.delete(rendered.keys().next().value);
    }
    return buf;
  }

  // ====================================== the engine side ======================================
  function syncChannel(i) {
    if (!seq) return;
    const c = project.channels[i];
    if (!c) {
      seq.setChannel(i, null);
      return;
    }
    const base = { root: c.root, gain: c.gain, pan: c.pan, mute: effectiveMute(project, i) };
    if (c.kind === 'synth') {
      seq.setPatch(i, c.patch);
      seq.setChannel(i, { kind: 'synth', ...base });
    } else {
      seq.setChannel(i, { kind: 'sample', buffer: bufferOf(c), choke: c.choke, oneShot: c.oneShot, ...base });
    }
  }
  function syncChannels() {
    // (the channels in use, and the ones a removal just emptied)
    const n = Math.min(MAX_CHANNELS, Math.max(project.channels.length, syncedChannels));
    for (let i = 0; i < n; i++) syncChannel(i);
    syncedChannels = project.channels.length;
    laneDirty = true;
  }
  function buildFlat() {
    let f;
    if (songMode()) {
      f = flattenSong(project);
    } else {
      f = flattenPattern(project, pattern());
      const off = (project.loopOffset || 0) * TPB;
      if (off) {
        for (const n of f.notes) n[0] = (n[0] + off) % f.length;
        f.notes.sort((a, b) => a[0] - b[0]);
      }
    }
    flat = f;
    laneLen = Math.max(TPB, f.loopEnd - f.loopStart);
    laneNotes = f.notes.filter((n) => n[0] >= f.loopStart && n[0] < f.loopEnd).map((n) => [n[0] - f.loopStart, n[1], n[2], n[4]]);
    laneDirty = true;
    return f;
  }
  function syncSequence() {
    clearTimeout(seqTimer);
    seqTimer = 0;
    const f = buildFlat();
    if (seq) seq.setSequence(f);
  }
  function syncSequenceSoon() {
    buildFlat();
    if (!seqTimer) seqTimer = setTimeout(syncSequence, 25);
  }
  function syncAll() {
    if (seq) seq.config({ bpm: project.bpm });
    syncChannels();
    syncSequence();
  }

  // ====================================== saving and undo ======================================
  function commit() {
    undo.push(snapshot);
    if (undo.length > 200) undo.shift();
    redo.length = 0;
    snapshot = JSON.stringify(project);
    clearTimeout(saveTimer);
    saveTimer = setTimeout(() => saveProject(project), 300);
  }
  function restore(json) {
    const p = sanitizeProject(JSON.parse(json));
    if (!p) return;
    project = p;
    snapshot = json;
    selected = Math.min(selected, project.channels.length - 1);
    saveProject(project);
    arr.reset();
    renderAll();
    syncAll();
  }
  const doUndo = () => { if (undo.length) { redo.push(snapshot); restore(undo.pop()); } };
  const doRedo = () => { if (redo.length) { undo.push(snapshot); restore(redo.pop()); } };

  // ====================================== the view ======================================
  root.textContent = '';
  const toolbar = el('div', 'sx-toolbar');
  const work = el('div', 'sx-work');
  const browser = el('aside', 'sx-browser');
  const center = el('div', 'sx-center');
  const arrPane = el('section', 'sx-pane sx-arr');
  const dock = el('section', 'sx-pane sx-dock');
  center.append(arrPane, dock);
  work.append(browser, center);
  root.append(toolbar, work);

  // ---- toolbar ----
  const group = (...nodes) => {
    const g = el('div', 'sx-group');
    g.append(...nodes);
    return g;
  };
  const playBtn = iconButton('play', t('studio_play'), () => togglePlay(), 'sx-play');
  const stopBtn = iconButton('stop', t('studio_stop'), () => stop());
  const modeSeg = segmented([
    { value: 'pattern', icon: 'pattern', label: 'PAT', title: t('studio_mode_pattern') },
    { value: 'song', icon: 'song', label: 'SONG', title: t('studio_mode_song') }
  ], project.mode, (v) => setMode(v));
  const lcd = el('div', 'sx-lcd');
  const lcdPos = el('span', 'sx-lcd-pos', '1.1.1');
  lcdPos.title = t('studio_position');
  const bpmNum = numberDrag({
    min: 40, max: 300, step: 0.5, digits: 1, value: project.bpm, title: t('seq_tempo_title'),
    onInput: (v) => { project.bpm = v; if (seq) seq.config({ bpm: v }); laneDirty = true; },
    onChange: () => commit()
  });
  const lcdBpm = el('span', 'sx-lcd-unit', 'BPM');
  const follow = el('span', 'sx-chip');
  lcd.append(lcdPos, bpmNum.el, lcdBpm, follow);
  const toolSeg = segmented(TOOLS.map(([value, ic, key]) => ({ value, icon: ic, title: `${t(`studio_tool_${value}`)} (${key})` })), tool, (v) => { tool = v; });
  const snapSel = select(SNAPS.map(([v, l]) => [v, l === 'off' ? t('studio_snap_off') : l]), project.snap, (v) => {
    project.snap = Number(v) || STEP;
    roll.setSnap(project.snap);
    commit();
  }, t('studio_snap_title'));
  const snapWrap = el('label', 'sx-labeled');
  snapWrap.append(icon('magnet', 14), snapSel);
  snapWrap.title = t('studio_snap_title');
  const patSel = el('select', 'sx-select sx-pat');
  patSel.title = t('studio_pattern');
  const swingKnob = knob({
    min: 0, max: 0.6, value: project.swing, def: 0, size: 24, label: t('seq_swing'), format: (v) => `${Math.round(v * 100)} %`,
    onInput: (v) => { project.swing = v; syncSequenceSoon(); },
    onChange: () => commit()
  });
  const status = el('span', 'sx-status');
  const browserBtn = iconButton('browser', `${t('studio_view_browser')} (F8)`, () => toggleBrowser());
  const helpBtn = iconButton('keyboard', `${t('studio_help')} (F1)`, () => toggleHelp());
  const closeBtn = iconButton('close', t('close'), () => setOpen(false));
  toolbar.append(
    group(playBtn, stopBtn),
    modeSeg.el,
    lcd,
    toolSeg.el,
    snapWrap,
    group(patSel,
      iconButton('plus', `${t('studio_pattern_new')} (F4)`, () => addPattern()),
      iconButton('copy', t('studio_pattern_clone'), () => clonePattern()),
      iconButton('trash', t('studio_pattern_delete'), () => deletePattern())),
    swingKnob.el,
    status,
    group(iconButton('undo', t('studio_undo'), doUndo), iconButton('redo', t('studio_redo'), doRedo)),
    group(browserBtn, helpBtn, closeBtn)
  );

  // ---- arrangement ----
  const arrHead = el('header', 'sx-pane-head');
  const arrTitle = el('span', 'sx-pane-title');
  arrTitle.append(icon('timeline', 14), document.createTextNode(t('studio_arrangement')));
  const songSnapSel = select(SONG_SNAPS.map(([v, l]) => [v, l === 'off' ? t('studio_snap_off') : (v >= BAR ? t('studio_bars_n', { n: v / BAR }) : l)]), project.song.snap, (v) => {
    project.song.snap = Number(v) || BAR;
    commit();
  }, t('studio_snap_title'));
  const arrSnap = el('label', 'sx-labeled');
  arrSnap.append(icon('magnet', 14), songSnapSel);
  const arrHint = el('span', 'sx-hint', t('studio_arr_hint'));
  arrHead.append(arrTitle, arrSnap, arrHint);
  const arrHost = el('div', 'sx-canvas-host');
  arrPane.append(arrHead, arrHost);
  const arr = new Playlist(arrHost, {
    getProject: () => project,
    getTool: () => tool,
    onChange: () => { commit(); if (songMode()) syncSequenceSoon(); },
    onLocate: (tick) => { if (songMode() && seq) seq.locate(tick); },
    onOpenPattern: (id) => {
      const i = project.patterns.findIndex((p) => p.id === id);
      if (i >= 0) selectPattern(i);
      setDock('roll');
    },
    onUndo: doUndo,
    onRedo: doRedo,
    getPlayTick: () => (songMode() ? playTick() : -1)
  });

  // ---- dock: channel rack | piano roll, and the instrument ----
  const dockHead = el('header', 'sx-pane-head');
  const dockSeg = segmented([
    { value: 'rack', icon: 'rack', label: t('studio_channels'), title: `${t('studio_channels')} (F6)` },
    { value: 'roll', icon: 'piano', label: t('studio_pianoroll'), title: `${t('studio_pianoroll')} (F7)` },
    { value: 'sample', icon: 'wave', label: t('studio_sample'), title: `${t('studio_sample')} (F9)` }
  ], dockTab, (v) => setDock(v));
  const dockInfo = el('span', 'sx-hint');
  const pager = el('div', 'sx-seg sx-pager');
  dockHead.append(dockSeg.el, pager, dockInfo);
  const dockBody = el('div', 'sx-dock-body');
  const rack = el('div', 'sx-rack');
  const rollHost = el('div', 'sx-canvas-host sx-roll');
  const sampleHost = el('div', 'sx-canvas-host sx-sample');
  const inst = el('aside', 'sx-inst');
  dockBody.append(rack, rollHost, sampleHost, inst);
  dock.append(dockHead, dockBody);
  const roll = new PianoRoll(rollHost, {
    onChange: () => { commit(); syncSequenceSoon(); renderSteps(); arr.redraw(); },
    onAudition: (pitch, vel) => { if (ready()) seq.note(selected, pitch, vel, 0.35); },
    onLocate: (tick) => { if (!songMode() && seq) seq.locate(tick); },
    onUndo: doUndo,
    onRedo: doRedo,
    getPlayTick: () => patternPlayTick(),
    getTool: () => tool
  });

  // The sample editor: the waveform of the selected sample channel (sample-editor.js)
  const sampler = new SampleEditor(sampleHost, {
    onInput: () => showInfo(),
    onChange: () => { commit(); syncChannel(selected); showInfo(); renderInst(); },  // (the panel's knobs follow the handles)
    onAudition: () => { const c = project.channels[selected]; if (c && ready()) seq.note(selected, c.root, 0.85, 4); }
  });
  function showSample() {
    const c = project.channels[selected];
    if (c && c.kind === 'sample') {
      if (!c.edit) c.edit = { ...DEFAULT_EDIT };
      const src = sourceOf(c.sound);
      sampler.setSample({ buffer: src, edit: c.edit, color: c.color, name: c.name, empty: t(c.sound ? 'studio_sample_loading' : 'studio_sample_nosound') });
    } else {
      sampler.setSample({ empty: t('studio_sample_none') });
    }
    showInfo();
  }
  // The line at the right of the dock's header: what is shown
  function showInfo() {
    const c = project.channels[selected];
    if (dockTab === 'sample') dockInfo.textContent = [c ? c.name : '', sampler.info(), t('studio_sample_hint')].filter(Boolean).join('   ·   ');
    else dockInfo.textContent = c ? `${pattern().name}  ·  ${c.name}` : pattern().name;
  }

  // Audio files become sample channels: the file dialog, or files dropped on the Studio.
  async function importFiles(paths) {
    const list = paths || await window.api.pickSamples();
    if (!list || !list.length) return;
    let added = 0;
    for (const path of list) {
      if (project.channels.length >= MAX_CHANNELS) {
        flashStatus(t('studio_channels_full', { n: MAX_CHANNELS }));
        break;
      }
      project.channels.push(sampleChannel(`file:${path}`, baseName(path).slice(0, 40), CHANNEL_COLORS[project.channels.length % CHANNEL_COLORS.length]));
      added++;
    }
    if (!added) return;
    selected = project.channels.length - 1;
    commit();
    renderAll();
    syncAll();
    setDock('sample');
  }
  root.addEventListener('dragover', (e) => {
    if (e.dataTransfer && [...e.dataTransfer.types].includes('Files')) e.preventDefault();
  });
  root.addEventListener('drop', (e) => {
    const files = e.dataTransfer ? [...e.dataTransfer.files] : [];
    if (!files.length) return;
    e.preventDefault();
    const paths = files.map((f) => (window.api.pathForFile ? window.api.pathForFile(f) : '')).filter((p) => /\.(mp3|wav|ogg|flac|m4a|aac|aif|aiff|opus|webm)$/i.test(p));
    if (paths.length) importFiles(paths); else flashStatus(t('studio_drop_none'));
  });

  // ---- browser ----
  function renderBrowser() {
    browser.textContent = '';
    const section = (titleKey, ...actions) => {
      const h = el('header', 'sx-pane-head');
      h.append(el('span', 'sx-pane-title', t(titleKey)), ...actions);
      browser.appendChild(h);
      const list = el('div', 'sx-list');
      browser.appendChild(list);
      return list;
    };
    const pats = section('studio_patterns', iconButton('plus', `${t('studio_pattern_new')} (F4)`, () => addPattern(), 'sx-ghost'));
    project.patterns.forEach((p, i) => {
      const item = el('button', 'sx-item' + (i === project.current ? ' on' : ''));
      item.style.setProperty('--dot', patternColor(project, p.id));
      item.append(el('i', 'sx-dot'), el('span', 'sx-item-name', p.name), el('span', 'sx-item-meta', t('studio_bars_n', { n: p.bars })));
      item.title = t('studio_pattern_item_title');
      item.addEventListener('click', () => selectPattern(i));
      item.addEventListener('dblclick', () => rename(item.querySelector('.sx-item-name'), p.name, (name) => { p.name = name; commit(); renderAll(); }));
      pats.appendChild(item);
    });
    const add = (list, labelKey, items) => {
      if (!items.length) return;
      list.appendChild(el('div', 'sx-sub', t(labelKey)));
      for (const [value, label, ic] of items) {
        const item = el('button', 'sx-item');
        item.append(icon(ic, 13), el('span', 'sx-item-name', label), icon('plus', 11));
        item.title = t('studio_instrument_add_title');
        item.addEventListener('click', () => addChannel(value, label));
        list.appendChild(item);
      }
    };
    const ins = section('studio_instruments');
    const imp = el('button', 'sx-item sx-import');
    imp.append(icon('plus', 13), el('span', 'sx-item-name', t('studio_import')));
    imp.title = t('studio_import_title');
    imp.addEventListener('click', () => importFiles());
    ins.appendChild(imp);
    add(ins, 'studio_add_synth', PRESET_IDS.map((id) => [`synth:${id}`, presetName(id), 'wave']));
    add(ins, 'studio_add_kit', KIT_SOUNDS.map((id) => [`kit:${id}`, kitName(id), 'drum']));
    add(ins, 'studio_add_pads', samplerBank.map((p, n) => (p ? [`pad:${n}`, t('seq_sound_pad', { n: n + 1, name: p.name }), 'drum'] : null)).filter(Boolean));
  }

  // An inline rename: the label becomes a field until Enter / blur.
  function rename(label, value, done) {
    const input = el('input', 'sx-rename');
    input.value = value;
    label.replaceWith(input);
    input.focus();
    input.select();
    let over = false;
    const end = (keep) => {
      if (over) return;
      over = true;
      const name = input.value.trim().slice(0, 40);
      if (keep && name && name !== value) done(name); else renderAll();
    };
    input.addEventListener('blur', () => end(true));
    input.addEventListener('click', (e) => e.stopPropagation());
    input.addEventListener('keydown', (e) => {
      e.stopPropagation();
      if (e.key === 'Enter') input.blur();
      if (e.key === 'Escape') end(false);
    });
  }

  // ---- channel rack ----
  let stepCells = [];
  function renderRack() {
    rack.textContent = '';
    stepCells = [];
    project.channels.forEach((c, i) => {
      const row = el('div', 'sx-row' + (i === selected ? ' sel' : ''));
      row.style.setProperty('--ch', c.color);
      const name = el('button', 'sx-ch-name');
      const label = el('span', null, c.name);
      name.append(icon(c.kind === 'synth' ? 'wave' : 'drum', 12), label);
      name.title = t('studio_channel_title');
      name.addEventListener('click', () => selectChannel(i, true));
      name.addEventListener('dblclick', () => rename(label, c.name, (n) => { c.name = n; commit(); renderAll(); }));
      const mute = el('button', 'sx-btn sx-ms' + (c.mute ? ' on' : ''), 'M');
      mute.title = t('seq_mute_title');
      mute.addEventListener('click', () => { c.mute = !c.mute; commit(); syncChannels(); renderRack(); arr.redraw(); });
      const solo = el('button', 'sx-btn sx-ms solo' + (c.solo ? ' on' : ''), 'S');
      solo.title = t('studio_solo_title');
      solo.addEventListener('click', () => { c.solo = !c.solo; commit(); syncChannels(); renderRack(); });
      const vol = knob({
        min: 0, max: 1.5, value: c.gain, def: 1, size: 22, format: (v) => `${Math.round(v * 100)} %`,
        onInput: (v) => { c.gain = v; syncChannel(i); }, onChange: () => commit()
      });
      vol.el.title = t('seq_vol_title');
      const pan = knob({
        min: -1, max: 1, value: c.pan, def: 0, size: 22, bipolar: true,
        format: (v) => (Math.abs(v) < 0.005 ? 'C' : `${Math.round(Math.abs(v) * 100)} ${v < 0 ? 'L' : 'R'}`),
        onInput: (v) => { c.pan = v; syncChannel(i); }, onChange: () => commit()
      });
      pan.el.title = t('studio_pan_title');
      const steps = el('div', 'sx-steps');
      const cells = [];
      for (let s = 0; s < 16; s++) {
        const cell = el('button', 'sx-step' + (s % 4 === 0 ? ' beat' : ''));
        cell.tabIndex = -1;
        cell.addEventListener('click', () => toggleStep(i, s));
        steps.appendChild(cell);
        cells.push(cell);
      }
      stepCells.push(cells);
      const del = iconButton('trash', t('studio_channel_delete'), () => {
        if (project.channels.length <= 1) return;
        removeChannel(project, i);
        selected = Math.min(selected, project.channels.length - 1);
        commit();
        renderAll();
        syncAll();
      }, 'sx-ghost sx-del');
      row.append(name, mute, solo, vol.el, pan.el, steps, del);
      rack.appendChild(row);
    });
    renderSteps();
  }

  function renderSteps() {
    const p = pattern();
    const base = rackBar * BAR;
    stepCells.forEach((cells, i) => {
      const on = new Array(16).fill(false);
      for (const n of p.notes) {
        if (n.c !== i || n.t < base || n.t >= base + BAR) continue;
        on[Math.floor((n.t - base) / STEP)] = true;
      }
      cells.forEach((cell, s) => cell.classList.toggle('on', on[s]));
    });
  }

  function toggleStep(i, s) {
    const p = pattern();
    const t0 = rackBar * BAR + s * STEP;
    const there = p.notes.filter((n) => n.c === i && n.t >= t0 && n.t < t0 + STEP);
    if (there.length) {
      p.notes = p.notes.filter((n) => !there.includes(n));
    } else {
      const c = project.channels[i];
      p.notes.push({ c: i, t: t0, d: STEP, p: c.root, v: 100 });
      if (ready()) seq.note(i, c.root, 0.8, 0.3);
    }
    commit();
    syncSequenceSoon();
    renderSteps();
    showRoll();
    arr.redraw();
  }

  function renderPager() {
    pager.textContent = '';
    for (let b = 0; b < pattern().bars; b++) {
      const pb = el('button', 'sx-btn' + (b === rackBar ? ' on' : ''), String(b + 1));
      pb.title = t('studio_bar_page', { n: b + 1 });
      pb.addEventListener('click', () => { rackBar = b; renderPager(); renderSteps(); });
      pager.appendChild(pb);
    }
    const lenSel = select(LOOP_BEATS.map((b) => [b / 4, t('studio_beats', { n: b })]), [1, 2, 4, 8].includes(pattern().bars) ? pattern().bars : 2,
      (v) => setBars(Number(v) || 2), t('studio_length_title'));
    pager.appendChild(lenSel);
  }

  function selectChannel(i, audition) {
    selected = i;
    rack.querySelectorAll('.sx-row').forEach((r, k) => r.classList.toggle('sel', k === i));
    showRoll();
    showSample();
    renderInst();
    const c = project.channels[i];
    if (audition && c && ready()) seq.note(i, c.root, 0.7, 0.3);
  }

  function showRoll() {
    roll.setData({ notes: pattern().notes, channel: selected, colors: colors(), length: pattern().bars * BAR });
    showInfo();
  }

  // ---- the selected channel's instrument ----
  function soundOptions(sel, current) {
    sel.textContent = '';
    const add = (value, label) => {
      const o = el('option', null, label);
      o.value = value;
      sel.appendChild(o);
    };
    KIT_SOUNDS.forEach((id) => add(`kit:${id}`, kitName(id)));
    samplerBank.forEach((pad, n) => { if (pad) add(`pad:${n}`, t('seq_sound_pad', { n: n + 1, name: pad.name })); });
    const files = new Set(project.channels.filter((x) => x.kind === 'sample' && x.sound && x.sound.startsWith('file:')).map((x) => x.sound));
    if (current && current.startsWith('file:')) files.add(current);
    for (const f of files) add(f, baseName(f.slice(5)));
    if (current && ![...sel.options].some((o) => o.value === current)) add(current, t('seq_sound_pad_empty', { n: Number(current.split(':')[1]) + 1 }));
    sel.value = current || '';
  }

  function renderInst() {
    inst.textContent = '';
    const c = project.channels[selected];
    if (!c) return;
    inst.style.setProperty('--ch', c.color);
    const head = el('header', 'sx-pane-head');
    const title = el('span', 'sx-inst-title');
    title.append(el('i', 'sx-dot'), document.createTextNode(c.name));
    head.appendChild(title);
    inst.appendChild(head);
    const body = el('div', 'sx-inst-body');
    inst.appendChild(body);
    const sect = (titleKey) => {
      const s = el('div', 'sx-sect');
      s.appendChild(el('span', 'sx-sect-title', t(titleKey)));
      const row = el('div', 'sx-sect-row');
      s.appendChild(row);
      body.appendChild(s);
      return row;
    };
    const labeled = (labelKey, control, titleKey) => {
      const l = el('label', 'sx-field');
      l.append(el('span', null, t(labelKey)), control);
      if (titleKey) l.title = t(titleKey);
      return l;
    };
    const check = (value, onChange) => {
      const b = el('button', 'sx-btn sx-toggle' + (value ? ' on' : ''));
      b.setAttribute('role', 'switch');
      b.setAttribute('aria-checked', value ? 'true' : 'false');
      b.addEventListener('click', () => {
        const on = !b.classList.contains('on');
        b.classList.toggle('on', on);
        b.setAttribute('aria-checked', on ? 'true' : 'false');
        onChange(on);
      });
      return b;
    };
    if (c.kind === 'sample') {
      if (!c.edit) c.edit = { ...DEFAULT_EDIT };
      const ed = c.edit;
      const apply = () => { commit(); syncChannel(selected); sampler.redraw(); showInfo(); };
      const row = sect('studio_sound');
      const sel = el('select', 'sx-select');
      soundOptions(sel, c.sound);
      sel.addEventListener('pointerdown', () => soundOptions(sel, c.sound));
      sel.addEventListener('change', () => { c.sound = sel.value || null; c.edit = { ...DEFAULT_EDIT }; commit(); syncChannel(selected); showSample(); renderInst(); });
      row.appendChild(labeled('studio_sound', sel));
      row.appendChild(iconButton('plus', t('studio_import_title'), () => importFiles()));
      const tune = sect('studio_sect_tune');
      const semis = () => Math.round(ed.tune / 100);
      tune.appendChild(knob({
        min: -24, max: 24, step: 1, value: semis(), def: 0, bipolar: true, size: 30, label: t('studio_ed_pitch'), format: (v) => `${v > 0 ? '+' : ''}${v}`,
        onInput: (v) => { ed.tune = v * 100 + (ed.tune - semis() * 100); }, onChange: apply
      }).el);
      tune.appendChild(knob({
        min: -50, max: 50, step: 1, value: ed.tune - semis() * 100, def: 0, bipolar: true, size: 30, label: t('studio_ed_fine'), format: (v) => `${v > 0 ? '+' : ''}${v} ct`,
        onInput: (v) => { ed.tune = semis() * 100 + v; }, onChange: apply
      }).el);
      const rootNum = numberDrag({
        min: 0, max: 127, step: 1, value: c.root, title: t('studio_root_title'),
        onInput: (v) => { c.root = v; syncChannel(selected); }, onChange: () => commit()
      });
      tune.appendChild(labeled('studio_root', rootNum.el, 'studio_root_title'));
      // A loop made to last exactly N beats at the current tempo: its speed (and so its pitch) is set for it.
      const fitSel = select([[0, t('studio_ed_fit_none')], ...[1, 2, 4, 8, 16, 32].map((n) => [n, t('studio_beats', { n })])], 0, (v) => {
        const beats = Number(v);
        const src = sourceOf(c.sound);
        fitSel.value = '0';
        if (!beats || !src) return;
        const [a, b] = editRange(src, ed);
        const cents = Math.round(1200 * Math.log2(((b - a) / src.sampleRate) / (beats * 60 / (bpmNow() || 120))));
        if (Math.abs(cents) > 2400) {
          flashStatus(t('studio_ed_fit_far'));
          return;
        }
        ed.tune = cents;
        apply();
        renderInst();
      }, t('studio_ed_fit_title'));
      tune.appendChild(labeled('studio_ed_fit', fitSel, 'studio_ed_fit_title'));
      const shape = sect('studio_sect_shape');
      shape.appendChild(knob({
        min: 0, max: 2, value: ed.gain, def: 1, size: 30, label: t('studio_ed_gain'), format: (v) => `${Math.round(v * 100)} %`,
        onInput: (v) => { ed.gain = v; sampler.redraw(); }, onChange: apply
      }).el);
      // fades in seconds: the knob is logarithmic, its lowest position means none
      const fade = (key, labelKey) => knob({
        min: 0.001, max: 5, log: true, value: Math.max(0.001, ed[key] || 0), def: 0.001, size: 30, label: t(labelKey),
        format: (v) => (v <= 0.0011 ? '0' : v >= 1 ? `${v.toFixed(2)} s` : `${Math.round(v * 1000)} ms`),
        onInput: (v) => { ed[key] = v <= 0.0011 ? 0 : v; sampler.redraw(); }, onChange: apply
      }).el;
      shape.appendChild(fade('fadeIn', 'studio_ed_fadein'));
      shape.appendChild(fade('fadeOut', 'studio_ed_fadeout'));
      const opts = sect('studio_playback');
      opts.appendChild(labeled('studio_ed_reverse', check(ed.reverse, (on) => { ed.reverse = on; apply(); })));
      opts.appendChild(labeled('studio_ed_normalize', check(ed.normalize, (on) => { ed.normalize = on; apply(); }), 'studio_ed_normalize_title'));
      opts.appendChild(labeled('studio_oneshot', check(c.oneShot, (on) => { c.oneShot = on; commit(); syncChannel(selected); }), 'studio_oneshot_title'));
      opts.appendChild(labeled('studio_choke', check(c.choke, (on) => { c.choke = on; commit(); syncChannel(selected); }), 'studio_choke_title'));
      return;
    }
    const presetSel = select(PRESET_IDS.map((id) => [id, presetName(id)]), c.preset, (v) => {
      c.preset = v;
      c.patch = presetPatch(v);
      commit();
      syncChannel(selected);
      renderInst();
    }, t('studio_preset'));
    head.appendChild(presetSel);
    for (const [sectId, fields] of SYNTH_UI) {
      const row = sect(`studio_sect_${sectId}`);
      for (const [key, a, b, o = {}] of fields) {
        if (a === 'wave') {
          row.appendChild(labeled(`studio_syn_${key}`, select(WAVES.map((w) => [w, t(`studio_wave_${w}`)]), c.patch[key], (v) => {
            c.patch[key] = v;
            commit();
            syncChannel(selected);
          })));
        } else if (a === 'check') {
          row.appendChild(labeled(`studio_syn_${key}`, check(!!c.patch[key], (on) => { c.patch[key] = on; commit(); syncChannel(selected); })));
        } else {
          row.appendChild(knob({
            min: a, max: b, value: Number(c.patch[key]) || 0, def: presetPatch(c.preset)[key], size: 30, label: t(`studio_syn_${key}`),
            log: !!o.log, step: o.step || 0, bipolar: !!o.bipolar,
            onInput: (v) => { c.patch[key] = v; if (seq) seq.setPatch(selected, c.patch); },
            onChange: () => commit()
          }).el);
        }
      }
    }
  }

  // ---- patterns, channels, modes ----
  function renderPatternSelect() {
    patSel.textContent = '';
    project.patterns.forEach((p, i) => {
      const o = el('option', null, p.name);
      o.value = String(i);
      patSel.appendChild(o);
    });
    patSel.value = String(project.current);
  }
  function selectPattern(i) {
    if (i < 0 || i >= project.patterns.length) return;
    project.current = i;
    rackBar = 0;
    commit();
    renderAll();
    if (!songMode()) syncSequence();
  }
  function addPattern() {
    project.patterns.push(newPattern(`Pattern ${project.patterns.length + 1}`, pattern().bars));
    selectPattern(project.patterns.length - 1);
  }
  function clonePattern() {
    const src = pattern();
    const p = newPattern(`${src.name} 2`, src.bars);
    p.notes = src.notes.map((n) => ({ ...n }));
    project.patterns.push(p);
    selectPattern(project.patterns.length - 1);
  }
  function deletePattern() {
    if (project.patterns.length <= 1) return;
    removePattern(project, project.current);
    project.current = Math.min(project.current, project.patterns.length - 1);
    commit();
    arr.reset();
    renderAll();
    syncSequence();
  }
  function addChannel(value, label) {
    if (project.channels.length >= MAX_CHANNELS) {
      flashStatus(t('studio_channels_full', { n: MAX_CHANNELS }));
      return;
    }
    const color = CHANNEL_COLORS[project.channels.length % CHANNEL_COLORS.length];
    const [kind, id] = value.split(':');
    project.channels.push(kind === 'synth' ? synthChannel(id, label, color) : sampleChannel(value, label, color));
    selected = project.channels.length - 1;
    commit();
    renderAll();
    syncAll();
    if (ready()) seq.note(selected, 60, 0.7, 0.3);
  }
  function setBars(bars) {
    pattern().bars = bars;
    rackBar = Math.min(rackBar, bars - 1);
    commit();
    renderAll();
    syncSequence();
  }
  function setMode(mode) {
    project.mode = mode === 'song' ? 'song' : 'pattern';
    modeSeg.set(project.mode);
    commit();
    syncSequence();
    if (seq && seq.playing) seq.locate(flat.loopStart);
    renderLaneButtons();
    arr.redraw();
    roll.redraw();
  }
  function setDock(tab) {
    dockTab = tab === 'roll' || tab === 'sample' ? tab : 'rack';
    dockSeg.set(dockTab);
    dock.classList.toggle('roll', dockTab === 'roll');
    dock.classList.toggle('sample', dockTab === 'sample');
    pager.classList.toggle('hidden', dockTab !== 'rack');
    if (dockTab === 'roll') {
      roll.redraw();
      roll.canvas.focus();
    } else if (dockTab === 'sample') {
      showSample();
      sampler.redraw();
    }
    showInfo();
  }
  function toggleBrowser() {
    const hide = !work.classList.contains('no-browser');
    work.classList.toggle('no-browser', hide);
    browserBtn.classList.toggle('on', !hide);
  }

  function renderAll() {
    rackBar = Math.min(rackBar, pattern().bars - 1);
    renderPatternSelect();
    renderBrowser();
    renderPager();
    renderRack();
    showRoll();
    showSample();
    renderInst();
    bpmNum.set(project.bpm);
    swingKnob.set(project.swing);
    snapSel.value = String(SNAPS.some(([s]) => s === project.snap) ? project.snap : STEP);
    songSnapSel.value = String(SONG_SNAPS.some(([s]) => s === project.song.snap) ? project.song.snap : BAR);
    roll.setSnap(Number(snapSel.value));
    modeSeg.set(project.mode);
    renderLaneButtons();
    arr.redraw();
    refresh();
  }

  // ====================================== transport ======================================
  function bpmNow() {
    return seq && seq.following ? (getMasterBpm() || project.bpm) : project.bpm;
  }
  // The position heard now, in ticks of the sequence (-1 when stopped).
  function playTick() {
    if (!seq || !seq.running || !flat) return -1;
    const st = engine._lastState;
    let beat = seq.beat;
    if (beat < 0) return -1;
    if (st && Number.isFinite(st.t) && engine.engineNow) {
      const dt = engine.engineNow() - st.t;
      if (dt > -0.5 && dt < 0.5) beat += dt * bpmNow() / 60;
    }
    let tick = beat * TPB;
    const len = flat.loopEnd - flat.loopStart;
    if (len > 0 && tick >= flat.loopEnd) tick = flat.loopStart + (tick - flat.loopStart) % len;
    return tick;
  }
  // The piano roll's playhead: in pattern mode the position itself (minus the loop's shift).
  function patternPlayTick() {
    const tick = playTick();
    if (tick < 0 || songMode()) return -1;
    const len = pattern().bars * BAR;
    return ((tick - (project.loopOffset || 0) * TPB) % len + len) % len;
  }

  function refresh() {
    const playing = !!(seq && seq.playing);
    if (playBtn.classList.contains('on') !== playing) {
      setIcon(playBtn, playing ? 'stop' : 'play');
      setIcon(lanePlay, playing ? 'stop' : 'play');
    }
    playBtn.classList.toggle('on', playing);
    lanePlay.classList.toggle('on', playing);
    openBtn.classList.toggle('on', playing);
    const following = !!(seq && seq.following);
    const bpm = bpmNow();
    follow.textContent = following ? `MASTER ${bpm.toFixed(1)}` : t('studio_free');
    follow.classList.toggle('on', following);
    follow.title = following ? t('seq_status_follow', { bpm: bpm.toFixed(1) }) : t('seq_status_free', { bpm: project.bpm });
    status.textContent = ready() ? '' : t('seq_native_only');
    laneBpm.textContent = bpm ? bpm.toFixed(1) : '--.-';
    const tick = playTick();
    const at = tick >= 0 ? tick : 0;
    lcdPos.textContent = `${Math.floor(at / BAR) + 1}.${Math.floor((at % BAR) / TPB) + 1}.${Math.floor((at % TPB) / STEP) + 1}`;
    updateLaneVisibility();
  }

  function togglePlay() {
    if (!ready()) {
      flashStatus(t('seq_native_only'));
      return;
    }
    if (engine.resume) engine.resume();
    if (!seq.playing) {
      syncAll();        // the current sounds and notes, whatever happened since the launch
      seq.locate(flat.loopStart);
    }
    seq.play(!seq.playing);
    refresh();
  }
  function stop() {
    if (!seq) return;
    if (seq.playing) seq.play(false);
    seq.locate(flat ? flat.loopStart : 0);
    refresh();
  }

  // ====================================== the lane in the decks view ======================================
  const lane = el('div', 'wave-row studio-row hidden');
  lane.style.setProperty('--deck-color', '#c9d2e6');
  const laneBadge = el('span', 'deck-badge', 'ST');
  laneBadge.title = t('studio_lane_open');
  const laneCtl = el('span', 'st-lane-ctl');
  const lanePlay = iconButton('play', t('studio_play'), () => togglePlay(), 'st-lane-play');
  const laneLoops = el('div', 'sx-seg');
  const laneBack = el('button', 'sx-btn', '◂');
  laneBack.title = t('studio_lane_shift_back');
  const laneFwd = el('button', 'sx-btn', '▸');
  laneFwd.title = t('studio_lane_shift_fwd');
  laneCtl.append(lanePlay, laneLoops, laneBack, laneFwd);
  const laneCanvas = el('canvas');
  const laneBpm = el('span', 'wave-bpm', '--.-');
  lane.append(laneBadge, laneCtl, laneCanvas, laneBpm);
  let lanePinned = false;
  try { lanePinned = localStorage.getItem('studioLanePinned') === '1'; } catch { /* storage unavailable */ }
  // Where the decks' playhead crosses this lane and how wide their waveforms are (the
  // lane's canvas is narrower: its controls sit on its left). Measured twice a second.
  const laneGeo = { playX: null, deckW: null, at: -1e9 };
  let laneSig = '';
  if (wavesEl) {
    wavesEl.appendChild(lane);
    // a pin next to the waveform zoom buttons: keep the lane even while the Studio is stopped
    const zoomCtl = document.getElementById('wave-zoom-ctl');
    if (zoomCtl) {
      const lanePin = el('button', lanePinned ? 'on' : '', 'ST');
      lanePin.title = t('studio_lane_pin');
      lanePin.addEventListener('click', () => {
        lanePinned = !lanePinned;
        lanePin.classList.toggle('on', lanePinned);
        try { localStorage.setItem('studioLanePinned', lanePinned ? '1' : '0'); } catch { /* storage unavailable */ }
        updateLaneVisibility();
      });
      zoomCtl.prepend(lanePin);
    }
  }
  // Shown while the Studio plays, or pinned. The waveform rows then shrink
  // (.with-studio) so that the area keeps exactly the same height.
  function updateLaneVisibility() {
    const show = lanePinned || !!(seq && seq.playing);
    if (show === !lane.classList.contains('hidden')) return;
    lane.classList.toggle('hidden', !show);
    if (wavesEl) wavesEl.classList.toggle('with-studio', show);
    laneGeo.at = -1e9;
    laneDirty = true;
  }
  function measureLane(now) {
    if (now - laneGeo.at < 500 || lane.classList.contains('hidden')) return;
    laneGeo.at = now;
    const deckCanvas = wavesEl ? [...wavesEl.querySelectorAll('.wave-row:not(.studio-row) canvas')].find((c) => c.clientWidth > 0) : null;
    if (!deckCanvas || !laneCanvas.clientWidth) return;
    const d = deckCanvas.getBoundingClientRect();
    const l = laneCanvas.getBoundingClientRect();
    const playX = d.left + d.width / 2 - l.left;
    if (playX !== laneGeo.playX || d.width !== laneGeo.deckW) {
      laneGeo.playX = playX;
      laneGeo.deckW = d.width;
      laneDirty = true;
    }
  }

  function renderLaneButtons() {
    laneLoops.textContent = '';
    for (const b of LOOP_BEATS) {
      const btn = el('button', 'sx-btn' + (!songMode() && pattern().bars * 4 === b ? ' on' : ''), String(b));
      btn.title = t('studio_lane_loop', { n: b });
      btn.addEventListener('click', () => {
        if (songMode()) {  // the song's loop region: that many beats from its start
          project.song.loopEnd = (project.song.loopStart || 0) + b * TPB;
          commit();
          syncSequence();
          arr.redraw();
        } else {
          setBars(b / 4);
        }
      });
      laneLoops.appendChild(btn);
    }
  }

  function drawLane() {
    if (!flat || lane.classList.contains('hidden') || !laneCanvas.clientWidth) return;
    const tick = playTick();
    const win = Math.max(0.5, getWaveWindow ? getWaveWindow() : 8);
    const bpm = bpmNow() || 120;
    const sig = `${tick.toFixed(2)}|${win}|${bpm.toFixed(2)}|${laneCanvas.clientWidth}`;
    if (!laneDirty && sig === laneSig) return;
    laneDirty = false;
    laneSig = sig;
    const dpr = window.devicePixelRatio || 1;
    const W = laneCanvas.clientWidth, H = laneCanvas.clientHeight;
    if (laneCanvas.width !== Math.round(W * dpr) || laneCanvas.height !== Math.round(H * dpr)) {
      laneCanvas.width = Math.round(W * dpr);
      laneCanvas.height = Math.round(H * dpr);
    }
    const ctx = laneCanvas.getContext('2d');
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, W, H);
    const pos = tick >= 0 ? tick - flat.loopStart : 0;                      // ticks into the loop region
    const cx = laneGeo.playX != null ? laneGeo.playX : W / 2;               // the decks' playhead, in this canvas
    const pxTick = (laneGeo.deckW || W) / (win * bpm / 60 * TPB);          // the decks' time scale
    const len = laneLen;
    const left = pos - cx / pxTick, right = pos + (W - cx) / pxTick;
    for (let b = Math.floor(left / TPB); b * TPB <= right; b++) {
      const x = Math.round(cx + (b * TPB - pos) * pxTick);
      const inLoop = ((b * TPB) % len + len) % len;
      ctx.fillStyle = inLoop === 0 ? 'rgba(255,255,255,0.75)' : (inLoop % BAR === 0 ? 'rgba(255,255,255,0.3)' : 'rgba(255,255,255,0.1)');
      ctx.fillRect(x, 0, inLoop === 0 ? 2 : 1, H);
    }
    const rows = Math.max(1, project.channels.length);
    const rowH = Math.max(2, (H - 4) / rows);
    const dim = tick < 0 ? 0.55 : 1;
    const muted = project.channels.map((_, i) => effectiveMute(project, i));
    for (let k = Math.floor(left / len); k * len <= right; k++) {
      for (const n of laneNotes) {
        const x = cx + (k * len + n[0] - pos) * pxTick;
        if (x > W) break;
        const w = Math.max(2, n[1] * pxTick - 1);
        if (x + w < 0 || muted[n[2]]) continue;
        ctx.globalAlpha = dim * (0.4 + 0.6 * n[3] / 127);
        ctx.fillStyle = project.channels[n[2]] ? project.channels[n[2]].color : '#fff';
        ctx.fillRect(x, 2 + n[2] * rowH, w, Math.max(1.5, rowH - 1));
      }
    }
    ctx.globalAlpha = 1;
  }

  // ====================================== shortcuts and help ======================================
  const help = el('div', 'sx-help hidden');
  const helpPanel = el('div', 'sx-help-panel');
  const helpHead = el('header', 'sx-pane-head');
  helpHead.append(el('span', 'sx-pane-title', t('studio_help')), iconButton('close', t('close'), () => toggleHelp(false), 'sx-ghost'));
  const helpList = el('div', 'sx-help-list');
  for (const [keys, id] of SHORTCUTS) {
    const row = el('div', 'sx-help-row');
    const k = el('span', 'sx-keys');
    keys.split(' / ').forEach((part, i) => {
      if (i) k.appendChild(document.createTextNode(' / '));
      k.appendChild(el('kbd', null, part));
    });
    row.append(k, el('span', null, t(`studio_sc_${id}`)));
    helpList.appendChild(row);
  }
  helpPanel.append(helpHead, helpList);
  help.appendChild(helpPanel);
  help.addEventListener('pointerdown', (e) => { if (e.target === help) toggleHelp(false); });
  root.appendChild(help);
  function toggleHelp(show = help.classList.contains('hidden')) {
    help.classList.toggle('hidden', !show);
    helpBtn.classList.toggle('on', show);
  }

  function setTool(v) {
    tool = v;
    toolSeg.set(v);
    arr.redraw();
  }
  // Workspace keys (capture: before the editors, never while typing in a field)
  root.addEventListener('keydown', (e) => {
    if (/^(INPUT|TEXTAREA)$/.test(e.target.tagName) || e.target.isContentEditable) return;
    const ctrl = e.ctrlKey || e.metaKey;
    const k = e.key.length === 1 ? e.key.toLowerCase() : e.key;
    const canvas = e.target.tagName === 'CANVAS';
    let handled = true;
    if (k === 'Escape' && !help.classList.contains('hidden')) toggleHelp(false);
    else if (k === 'F1') toggleHelp();
    else if (k === ' ' && e.target.tagName !== 'SELECT') togglePlay();
    else if (k === 'Home') stop();
    else if (k === 'F4') addPattern();
    else if (k === 'F5') arr.canvas.focus();
    else if (k === 'F6') setDock('rack');
    else if (k === 'F7') setDock('roll');
    else if (k === 'F8') toggleBrowser();
    else if (k === 'F9') setDock('sample');
    else if (k === 'Tab' && !ctrl && !e.altKey) setDock(dockTab === 'rack' ? 'roll' : dockTab === 'roll' ? 'sample' : 'rack');
    else if (ctrl && k === 's') { saveProject(project); flashStatus(t('studio_saved')); }
    else if (ctrl && k === 'z' && !canvas) { if (e.shiftKey) doRedo(); else doUndo(); }
    else if (ctrl && k === 'y' && !canvas) doRedo();
    else if (!ctrl && !e.altKey && k === 'l') setMode(songMode() ? 'pattern' : 'song');
    else if (!ctrl && !e.altKey && (k === '+' || k === '=')) selectPattern(Math.min(project.patterns.length - 1, project.current + 1));
    else if (!ctrl && !e.altKey && k === '-') selectPattern(Math.max(0, project.current - 1));
    else if (!ctrl && !e.altKey && TOOLS.some((x) => x[2].toLowerCase() === k)) setTool(TOOLS.find((x) => x[2].toLowerCase() === k)[0]);
    else handled = false;
    if (handled) {
      e.preventDefault();
      e.stopPropagation();
    }
  }, true);

  // ====================================== wiring ======================================
  let lastRefresh = 0;
  function frame(now) {
    requestAnimationFrame(frame);
    if (!root.classList.contains('hidden')) {
      arr.frame();
      if (dockTab === 'roll') roll.frame();
      else if (dockTab === 'sample') sampler.frame();
    }
    measureLane(now);
    drawLane();
    if (now - lastRefresh > 120) {
      lastRefresh = now;
      refresh();
    }
  }

  function setOpen(open) {
    root.classList.toggle('hidden', !open);
    openBtn.classList.toggle('open', open);
    if (open) {
      renderAll();       // the pads' names and sounds may have changed
      syncChannels();
      arr.redraw();
      roll.redraw();
      arr.canvas.focus();
    }
  }

  patSel.addEventListener('change', () => selectPattern(Number(patSel.value) || 0));
  laneBadge.addEventListener('click', () => setOpen(true));
  const shiftLoop = (d) => {
    project.loopOffset = (((project.loopOffset || 0) + d) % 4 + 4) % 4;
    commit();
    syncSequence();
  };
  laneBack.addEventListener('click', () => shiftLoop(-1));
  laneFwd.addEventListener('click', () => shiftLoop(1));
  openBtn.addEventListener('click', () => setOpen(root.classList.contains('hidden')));

  // The saved project is in the engine from the start (it only plays on PLAY).
  browserBtn.classList.add('on');
  setDock('rack');
  renderAll();
  syncAll();
  requestAnimationFrame(frame);
  return {
    open: () => setOpen(true),
    close: () => setOpen(false),
    get project() { return project; },
    /** The position heard now, in ticks of the sequence (-1 when stopped). */
    playTick: () => playTick(),
    /** The editors (debugging and automation). */
    editors: { arrangement: arr, pianoRoll: roll, sample: sampler },
    /** Adds audio files as sample channels (paths; no argument = the file dialog). */
    importFiles: (paths) => importFiles(paths)
  };
}
