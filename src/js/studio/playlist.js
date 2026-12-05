// OpenMix Studio: the ARRANGEMENT (the timeline at the centre of the Studio).
// Tracks from top to bottom, time from left to right in bars; a CLIP plays a
// pattern for its length (the pattern repeats inside a longer clip). A canvas
// editor: add, move across time and tracks, resize, slice, mute, delete,
// select, copy / paste, duplicate; the ruler sets the loop region and the
// playhead. It edits project.song directly and calls onChange() after every
// edit; the owner (studio.js) saves and tells the engine.
//
// Mouse, with the current tool (draw / paint / slice / delete / select / mute):
// click an empty place = a clip of the current pattern, drag a clip = move,
// drag its right end = resize, double click = open its pattern, right click =
// delete, Ctrl or Shift + drag = select a zone; in the ruler: click = move
// the playhead, drag = loop region, double click = no loop. Wheel = scroll
// (Shift: sideways), Ctrl + wheel = zoom in time, Alt + wheel = track height.

import { TPB, BAR, STEP, SONG_TRACKS, SONG_MAX_BARS, newClip, patternColor, songLength } from './project.js';

const HEAD_W = 136;   // track headers
const RULER_H = 24;
const EDGE = 7;       // px of a clip's right end that resize it

export class Playlist {
  /**
   * host: the element the canvas fills. opts: getProject(), getTool(), onChange(),
   * onLocate(tick), onOpenPattern(id), onUndo(), onRedo(), getPlayTick() (-1 = stopped).
   */
  constructor(host, opts = {}) {
    this.host = host;
    this.opts = opts;
    this.canvas = document.createElement('canvas');
    this.canvas.tabIndex = 0;
    this.canvas.className = 'st-canvas';
    host.appendChild(this.canvas);
    this.ctx = this.canvas.getContext('2d');
    this.pxTick = 0.045;
    this.trackH = 44;
    this.scrollX = 0;   // ticks
    this.scrollY = 0;   // px
    this.sel = new Set();
    this.clip = [];     // copied clips (relative)
    this.drag = null;
    this.hover = { tick: 0, track: 0 };
    this._dirty = true;
    this._fitted = false;
    this._wire();
    new ResizeObserver(() => { this._fit(); this.redraw(); }).observe(host);
    this._fit();
  }

  get project() { return this.opts.getProject(); }
  get song() { return this.project.song; }
  get snap() { return Math.max(1, this.song.snap || BAR); }
  get tool() { return this.opts.getTool ? this.opts.getTool() : 'draw'; }
  redraw() { this._dirty = true; }
  /** The project changed under the editor (undo, another pattern list). */
  reset() { this.sel.clear(); this.redraw(); }

  get W() { return this.canvas.clientWidth; }
  get H() { return this.canvas.clientHeight; }
  x(tick) { return HEAD_W + (tick - this.scrollX) * this.pxTick; }
  tickAt(px) { return this.scrollX + (px - HEAD_W) / this.pxTick; }
  y(track) { return RULER_H + track * this.trackH - this.scrollY; }
  trackAt(py) { return Math.floor((py - RULER_H + this.scrollY) / this.trackH); }
  floorTick(t, free) { return free ? Math.max(0, Math.round(t)) : Math.max(0, Math.floor(t / this.snap) * this.snap); }
  roundTick(t, free) { return free ? Math.round(t) : Math.round(t / this.snap) * this.snap; }
  _patternLen(id) {
    const p = this.project.patterns.find((x) => x.id === id);
    return p ? p.bars * BAR : BAR;
  }

  _fit() {
    const dpr = window.devicePixelRatio || 1;
    const w = Math.max(1, Math.round(this.host.clientWidth * dpr));
    const h = Math.max(1, Math.round(this.host.clientHeight * dpr));
    if (this.canvas.width !== w || this.canvas.height !== h) {
      this.canvas.width = w;
      this.canvas.height = h;
    }
    this._clamp();
  }
  _clamp() {
    const maxY = Math.max(0, SONG_TRACKS * this.trackH - (this.H - RULER_H));
    this.scrollY = Math.min(maxY, Math.max(0, this.scrollY));
    const maxX = Math.max(0, SONG_MAX_BARS * BAR - (this.W - HEAD_W) / this.pxTick);
    this.scrollX = Math.min(maxX, Math.max(0, this.scrollX));
  }
  // 16 bars (or the whole song when it is longer, up to 64) fill the width at first.
  _fitSong() {
    const room = this.W - HEAD_W - 12;
    if (room <= 0) return;
    const bars = Math.min(64, Math.max(16, songLength(this.project) / BAR + 4));
    this.pxTick = room / (bars * BAR);
    // ... and the tracks fill the height (between 36 and 64 px each)
    const rows = Math.floor((this.H - RULER_H) / SONG_TRACKS);
    if (rows > 0) this.trackH = Math.min(64, Math.max(36, rows));
    this._fitted = true;
  }

  _clipAt(px, py) {
    if (px < HEAD_W || py < RULER_H) return null;
    const track = this.trackAt(py);
    const tick = this.tickAt(px);
    const clips = this.song.clips;
    for (let i = clips.length - 1; i >= 0; i--) {
      const c = clips[i];
      if (c.track === track && tick >= c.start && tick < c.start + c.length) return c;
    }
    return null;
  }

  _changed() {
    this.redraw();
    if (this.opts.onChange) this.opts.onChange();
  }
  _remove(set) {
    if (!set.size) return;
    this.song.clips = this.song.clips.filter((c) => !set.has(c));
    for (const c of set) this.sel.delete(c);
  }
  _add(track, start) {
    const p = this.project.patterns[this.project.current];
    if (!p || track < 0 || track >= SONG_TRACKS) return null;
    const c = newClip(track, p.id, start, p.bars * BAR);
    this.song.clips.push(c);
    return c;
  }

  _wire() {
    const c = this.canvas;
    c.addEventListener('contextmenu', (e) => e.preventDefault());
    c.addEventListener('pointerdown', (e) => this._down(e));
    c.addEventListener('pointermove', (e) => this._move(e));
    c.addEventListener('pointerup', (e) => this._up(e));
    c.addEventListener('pointercancel', (e) => this._up(e));
    c.addEventListener('dblclick', (e) => this._dbl(e));
    c.addEventListener('wheel', (e) => this._wheel(e), { passive: false });
    c.addEventListener('keydown', (e) => this._key(e));
  }
  _pos(e) {
    const r = this.canvas.getBoundingClientRect();
    return { px: e.clientX - r.left, py: e.clientY - r.top };
  }

  _down(e) {
    const { px, py } = this._pos(e);
    this.canvas.focus();
    this.canvas.setPointerCapture(e.pointerId);
    const free = e.altKey;
    if (py < RULER_H) {  // ruler: playhead (click) or loop region (drag)
      if (px >= HEAD_W) this.drag = { mode: 'ruler', t0: this.floorTick(this.tickAt(px), free), moved: false, x0: px };
      return;
    }
    if (px < HEAD_W) {  // track header: mute / solo
      const track = this.trackAt(py);
      const tr = this.song.tracks[track];
      if (!tr) return;
      if (px > HEAD_W - 44 && px <= HEAD_W - 24) tr.mute = !tr.mute;
      else if (px > HEAD_W - 24) tr.solo = !tr.solo;
      else return;
      this._changed();
      return;
    }
    const hit = this._clipAt(px, py);
    const tool = this.tool;
    if (e.button === 2 || tool === 'delete') {
      this.drag = { mode: 'erase', changed: false };
      if (hit) {
        this._remove(new Set([hit]));
        this.drag.changed = true;
        this.redraw();
      }
      return;
    }
    if (hit && tool === 'slice') {
      const at = this.roundTick(this.tickAt(px), free);
      if (at > hit.start && at < hit.start + hit.length) {
        // (the second half starts where the pattern is at that point only when the cut is on a pattern boundary)
        const rest = newClip(hit.track, hit.pattern, at, hit.start + hit.length - at);
        rest.mute = hit.mute;
        hit.length = at - hit.start;
        this.song.clips.push(rest);
        this._changed();
      }
      return;
    }
    if (hit && tool === 'mute') {
      hit.mute = !hit.mute;
      this._changed();
      return;
    }
    if (hit) {
      if (e.ctrlKey || e.shiftKey) {
        if (this.sel.has(hit)) this.sel.delete(hit); else this.sel.add(hit);
      } else if (!this.sel.has(hit)) {
        this.sel = new Set([hit]);
      }
      const nearEnd = px > this.x(hit.start + hit.length) - EDGE && hit.length * this.pxTick > 2 * EDGE;
      this.drag = {
        mode: nearEnd ? 'resize' : 'move', tick0: this.tickAt(px), track0: this.trackAt(py), changed: false,
        start: [...this.sel].map((c) => ({ c, start: c.start, length: c.length, track: c.track }))
      };
      this.redraw();
      return;
    }
    if (tool === 'select' || e.ctrlKey || e.shiftKey) {
      this.drag = { mode: 'band', x0: px, y0: py, x1: px, y1: py, add: new Set(e.ctrlKey || e.shiftKey ? this.sel : []) };
      return;
    }
    if (tool === 'draw' || tool === 'paint') {
      const c = this._add(this.trackAt(py), this.floorTick(this.tickAt(px), free));
      if (!c) return;
      this.sel = new Set([c]);
      this.drag = tool === 'paint'
        ? { mode: 'paint', track: c.track, end: c.start + c.length, changed: true }
        : { mode: 'move', tick0: this.tickAt(px), track0: c.track, changed: true, start: [{ c, start: c.start, length: c.length, track: c.track }] };
      this.redraw();
    }
  }

  _move(e) {
    const { px, py } = this._pos(e);
    this.hover = { tick: Math.max(0, this.tickAt(px)), track: this.trackAt(py) };
    const d = this.drag;
    if (!d) {
      const hit = this._clipAt(px, py);
      const tool = this.tool;
      this.canvas.style.cursor = hit && tool !== 'slice' && tool !== 'delete' && tool !== 'mute' && px > this.x(hit.start + hit.length) - EDGE && hit.length * this.pxTick > 2 * EDGE
        ? 'ew-resize' : (tool === 'slice' && hit ? 'col-resize' : 'default');
      return;
    }
    const free = e.altKey;
    if (d.mode === 'ruler') {
      if (Math.abs(px - d.x0) > 4) d.moved = true;
      if (d.moved) {
        const t1 = this.roundTick(this.tickAt(px), free);
        this.song.loopStart = Math.max(0, Math.min(d.t0, t1));
        this.song.loopEnd = Math.max(d.t0, t1);
        if (this.song.loopEnd - this.song.loopStart < TPB) this.song.loopEnd = this.song.loopStart + Math.max(TPB, this.snap);
        this.redraw();
      }
    } else if (d.mode === 'erase') {
      const hit = this._clipAt(px, py);
      if (hit) {
        this._remove(new Set([hit]));
        d.changed = true;
        this.redraw();
      }
    } else if (d.mode === 'paint') {
      // a new clip each time the pointer passes the end of the last one
      while (this.tickAt(px) >= d.end) {
        const c = this._add(d.track, d.end);
        if (!c) break;
        d.end = c.start + c.length;
        this.redraw();
      }
    } else if (d.mode === 'band') {
      d.x1 = px;
      d.y1 = py;
      const t0 = this.tickAt(Math.min(d.x0, d.x1)), t1 = this.tickAt(Math.max(d.x0, d.x1));
      const r0 = this.trackAt(Math.min(d.y0, d.y1)), r1 = this.trackAt(Math.max(d.y0, d.y1));
      this.sel = new Set(d.add);
      for (const c of this.song.clips) if (c.start < t1 && c.start + c.length > t0 && c.track >= r0 && c.track <= r1) this.sel.add(c);
      this.redraw();
    } else if (d.mode === 'move') {
      const dt = this.roundTick(this.tickAt(px) - d.tick0, free);
      const dr = this.trackAt(py) - d.track0;
      for (const s of d.start) {
        const start = Math.max(0, s.start + dt);
        const track = Math.max(0, Math.min(SONG_TRACKS - 1, s.track + dr));
        if (start !== s.c.start || track !== s.c.track) d.changed = true;
        s.c.start = start;
        s.c.track = track;
      }
      if (d.changed) this.redraw();
    } else if (d.mode === 'resize') {
      const dt = this.roundTick(this.tickAt(px) - d.tick0, free);
      for (const s of d.start) s.c.length = Math.max(free ? STEP : Math.min(this.snap, s.length), s.length + dt);
      d.changed = true;
      this.redraw();
    }
  }

  _up(e) {
    const d = this.drag;
    this.drag = null;
    try { this.canvas.releasePointerCapture(e.pointerId); } catch { /* not captured */ }
    if (!d) return;
    if (d.mode === 'ruler') {
      if (!d.moved) {
        if (this.opts.onLocate) this.opts.onLocate(d.t0);
      } else {
        this._changed();
      }
    } else if (d.mode === 'band') {
      this.redraw();
    } else if (d.changed) {
      this._changed();
    }
  }

  _dbl(e) {
    const { px, py } = this._pos(e);
    if (py < RULER_H && px >= HEAD_W) {  // no loop region: the whole song
      this.song.loopStart = 0;
      this.song.loopEnd = 0;
      this._changed();
      return;
    }
    const hit = this._clipAt(px, py);
    if (hit && this.opts.onOpenPattern) this.opts.onOpenPattern(hit.pattern);
  }

  _wheel(e) {
    e.preventDefault();
    const { px } = this._pos(e);
    if (e.ctrlKey) {
      const at = this.tickAt(px);
      this.pxTick = Math.min(1.2, Math.max(0.006, this.pxTick * (e.deltaY > 0 ? 1 / 1.2 : 1.2)));
      this.scrollX = at - (px - HEAD_W) / this.pxTick;
    } else if (e.altKey) {
      this.trackH = Math.min(96, Math.max(24, this.trackH + (e.deltaY > 0 ? -4 : 4)));
    } else if (e.shiftKey || Math.abs(e.deltaX) > Math.abs(e.deltaY)) {
      this.scrollX += (e.deltaX || e.deltaY) / this.pxTick;
    } else {
      this.scrollY += e.deltaY;
    }
    this._clamp();
    this.redraw();
  }

  /** Splits the selected clips (or the clips under the playhead) at `tick`. */
  splitAt(tick) {
    const targets = this.sel.size ? [...this.sel] : this.song.clips.slice();
    let any = false;
    for (const c of targets) {
      if (!(tick > c.start && tick < c.start + c.length)) continue;
      const rest = newClip(c.track, c.pattern, tick, c.start + c.length - tick);
      rest.mute = c.mute;
      c.length = tick - c.start;
      this.song.clips.push(rest);
      any = true;
    }
    if (any) this._changed();
  }
  duplicateSelection() {
    if (!this.sel.size) return;
    const arr = [...this.sel];
    const t0 = Math.min(...arr.map((c) => c.start)), t1 = Math.max(...arr.map((c) => c.start + c.length));
    const span = Math.max(this.snap, Math.ceil((t1 - t0) / this.snap) * this.snap);
    const added = arr.map((c) => {
      const n = newClip(c.track, c.pattern, c.start + span, c.length);
      n.mute = c.mute;
      this.song.clips.push(n);
      return n;
    });
    this.sel = new Set(added);
    this._changed();
  }
  loopSelection() {
    if (!this.sel.size) return;
    const arr = [...this.sel];
    this.song.loopStart = Math.min(...arr.map((c) => c.start));
    this.song.loopEnd = Math.max(...arr.map((c) => c.start + c.length));
    this._changed();
  }

  _key(e) {
    const ctrl = e.ctrlKey || e.metaKey;
    const k = e.key.length === 1 ? e.key.toLowerCase() : e.key;
    let handled = true;
    if (k === 'Delete' || k === 'Backspace') {
      if (this.sel.size) {
        this._remove(new Set(this.sel));
        this._changed();
      }
    } else if (ctrl && k === 'a') {
      this.sel = new Set(this.song.clips);
      this.redraw();
    } else if (ctrl && (k === 'c' || k === 'x')) {
      if (this.sel.size) {
        const arr = [...this.sel];
        const t0 = Math.min(...arr.map((c) => c.start)), r0 = Math.min(...arr.map((c) => c.track));
        this.clip = arr.map((c) => ({ dt: c.start - t0, dr: c.track - r0, pattern: c.pattern, length: c.length, mute: c.mute }));
        if (k === 'x') {
          this._remove(new Set(this.sel));
          this._changed();
        }
      }
    } else if (ctrl && k === 'v') {
      if (this.clip.length) {
        const at = this.floorTick(this.hover.tick);
        const row = Math.max(0, Math.min(SONG_TRACKS - 1, this.hover.track));
        const ids = new Set(this.project.patterns.map((p) => p.id));
        const added = [];
        for (const c of this.clip) {
          if (!ids.has(c.pattern) || row + c.dr >= SONG_TRACKS) continue;
          const n = newClip(row + c.dr, c.pattern, at + c.dt, c.length);
          n.mute = c.mute;
          this.song.clips.push(n);
          added.push(n);
        }
        if (added.length) {
          this.sel = new Set(added);
          this._changed();
        }
      }
    } else if (ctrl && (k === 'd' || k === 'b')) {
      this.duplicateSelection();
    } else if (ctrl && k === 'e') {
      const play = this.opts.getPlayTick ? this.opts.getPlayTick() : -1;
      this.splitAt(this.roundTick(play >= 0 ? play : this.hover.tick));
    } else if (ctrl && k === 'l') {
      this.loopSelection();
    } else if (ctrl && k === 'z') {
      if (e.shiftKey) { if (this.opts.onRedo) this.opts.onRedo(); } else if (this.opts.onUndo) this.opts.onUndo();
    } else if (ctrl && k === 'y') {
      if (this.opts.onRedo) this.opts.onRedo();
    } else if (!ctrl && k === '0') {
      if (this.sel.size) {
        const on = ![...this.sel].every((c) => c.mute);
        for (const c of this.sel) c.mute = on;
        this._changed();
      }
    } else if (!ctrl && (k === 'ArrowLeft' || k === 'ArrowRight')) {
      const dt = (k === 'ArrowRight' ? 1 : -1) * this.snap;
      if (this.sel.size) {
        for (const c of this.sel) c.start = Math.max(0, c.start + dt);
        this._changed();
      }
    } else if (!ctrl && (k === 'ArrowUp' || k === 'ArrowDown')) {
      const dr = k === 'ArrowDown' ? 1 : -1;
      if (this.sel.size) {
        for (const c of this.sel) c.track = Math.max(0, Math.min(SONG_TRACKS - 1, c.track + dr));
        this._changed();
      }
    } else {
      handled = false;
    }
    if (handled) {
      e.preventDefault();
      e.stopPropagation();
    }
  }

  // ---- drawing ----
  frame() {
    const play = this.opts.getPlayTick ? this.opts.getPlayTick() : -1;
    if (play !== this._play) {
      this._play = play;
      this._dirty = true;
    }
    if (!this._dirty) return;
    this._dirty = false;
    if (!this._fitted && this.W > HEAD_W + 12) this._fitSong();
    this._draw();
  }

  _draw() {
    const ctx = this.ctx;
    const dpr = this.canvas.width / Math.max(1, this.W);
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    const W = this.W, H = this.H;
    const project = this.project, song = this.song;
    const css = getComputedStyle(this.canvas);
    const cText = css.getPropertyValue('--st-text').trim() || '#d7dbe6';
    const cDim = css.getPropertyValue('--st-dim').trim() || '#7d8596';
    ctx.clearRect(0, 0, W, H);
    ctx.font = '10.5px system-ui, sans-serif';
    ctx.textBaseline = 'middle';
    // track rows
    ctx.save();
    ctx.beginPath();
    ctx.rect(0, RULER_H, W, H - RULER_H);
    ctx.clip();
    for (let r = 0; r < SONG_TRACKS; r++) {
      const y = this.y(r);
      if (y > H || y + this.trackH < RULER_H) continue;
      ctx.fillStyle = r % 2 ? '#121419' : '#14171d';
      ctx.fillRect(HEAD_W, y, W - HEAD_W, this.trackH);
      ctx.fillStyle = 'rgba(255,255,255,0.05)';
      ctx.fillRect(0, y + this.trackH - 1, W, 1);
    }
    // time grid
    const t0 = this.tickAt(HEAD_W), t1 = this.tickAt(W);
    const barPx = BAR * this.pxTick;
    const unit = barPx >= 220 ? STEP : barPx >= 56 ? TPB : BAR;
    for (let t = Math.max(0, Math.floor(t0 / unit) * unit); t <= t1; t += unit) {
      const x = Math.round(this.x(t)) + 0.5;
      if (x < HEAD_W) continue;
      const bar = t % BAR === 0;
      if (bar && barPx < 14 && (t / BAR) % 4 !== 0) continue;
      ctx.strokeStyle = bar ? ((t / BAR) % 4 === 0 ? 'rgba(255,255,255,0.20)' : 'rgba(255,255,255,0.10)') : (t % TPB === 0 ? 'rgba(255,255,255,0.055)' : 'rgba(255,255,255,0.03)');
      ctx.beginPath();
      ctx.moveTo(x, RULER_H);
      ctx.lineTo(x, H);
      ctx.stroke();
    }
    // loop region
    const hasLoop = song.loopEnd > song.loopStart;
    if (hasLoop) {
      ctx.fillStyle = 'rgba(47,185,245,0.07)';
      ctx.fillRect(this.x(song.loopStart), RULER_H, (song.loopEnd - song.loopStart) * this.pxTick, H - RULER_H);
    }
    // clips
    const byId = new Map(project.patterns.map((p) => [p.id, p]));
    const soloed = song.tracks.some((tr) => tr.solo);
    for (const c of song.clips) {
      const x = this.x(c.start), w = Math.max(3, c.length * this.pxTick - 1), y = this.y(c.track) + 2, h = this.trackH - 5;
      if (x + w < HEAD_W || x > W || y > H || y + h < RULER_H) continue;
      const p = byId.get(c.pattern);
      const tr = song.tracks[c.track];
      const off = c.mute || (tr && (tr.mute || (soloed && !tr.solo)));
      const color = patternColor(project, c.pattern);
      ctx.globalAlpha = off ? 0.28 : 0.26;
      ctx.fillStyle = color;
      ctx.fillRect(x, y, w, h);
      ctx.globalAlpha = off ? 0.4 : 1;
      ctx.fillRect(x, y, w, 12);       // title strip
      ctx.fillRect(x, y, 2, h);
      // the pattern's notes, small
      if (p && w > 18 && h > 20) {
        let lo = 127, hi = 0;
        for (const n of p.notes) { if (n.p < lo) lo = n.p; if (n.p > hi) hi = n.p; }
        const span = Math.max(12, hi - lo + 1), plen = p.bars * BAR, body = h - 15;
        ctx.save();
        ctx.beginPath();
        ctx.rect(Math.max(x, HEAD_W), y + 12, w, h - 12);
        ctx.clip();
        ctx.globalAlpha = off ? 0.35 : 0.9;
        for (let rep = 0; rep < c.length; rep += plen) {
          for (const n of p.notes) {
            const nx = x + (rep + n.t) * this.pxTick;
            if (rep + n.t >= c.length || nx > W) continue;
            ctx.fillRect(nx, y + 13 + (1 - (n.p - lo + 0.5) / span) * body, Math.max(1.5, Math.min(n.d, c.length - rep - n.t) * this.pxTick - 0.5), 1.5);
          }
        }
        ctx.restore();
      }
      ctx.globalAlpha = 1;
      if (w > 30) {
        ctx.save();
        ctx.beginPath();
        ctx.rect(Math.max(x, HEAD_W), y, w - 2, 12);
        ctx.clip();
        ctx.fillStyle = '#0b0d12';
        ctx.font = '600 9.5px system-ui, sans-serif';
        ctx.fillText(p ? p.name : '?', Math.max(x, HEAD_W) + 5, y + 6.5);
        ctx.restore();
      }
      if (this.sel.has(c)) {
        ctx.strokeStyle = '#fff';
        ctx.lineWidth = 1.5;
        ctx.strokeRect(x + 0.75, y + 0.75, w - 1.5, h - 1.5);
        ctx.lineWidth = 1;
      }
    }
    // track headers
    for (let r = 0; r < SONG_TRACKS; r++) {
      const y = this.y(r);
      if (y > H || y + this.trackH < RULER_H) continue;
      const tr = song.tracks[r];
      ctx.fillStyle = '#181b22';
      ctx.fillRect(0, y, HEAD_W - 1, this.trackH - 1);
      ctx.fillStyle = cText;
      ctx.font = '600 10.5px system-ui, sans-serif';
      ctx.fillText(tr.name, 10, y + this.trackH / 2);
      const box = (bx, label, on, color) => {
        ctx.fillStyle = on ? color : 'rgba(255,255,255,0.06)';
        ctx.fillRect(bx, y + this.trackH / 2 - 8, 16, 16);
        ctx.fillStyle = on ? '#0b0d12' : cDim;
        ctx.font = '700 9px system-ui, sans-serif';
        ctx.fillText(label, bx + 4.5, y + this.trackH / 2 + 0.5);
      };
      box(HEAD_W - 42, 'M', tr.mute, '#ffb547');
      box(HEAD_W - 22, 'S', tr.solo, '#7bd96a');
    }
    ctx.restore();
    // ruler
    ctx.fillStyle = '#0f1116';
    ctx.fillRect(0, 0, W, RULER_H);
    ctx.fillStyle = 'rgba(255,255,255,0.08)';
    ctx.fillRect(0, RULER_H - 1, W, 1);
    if (hasLoop) {
      ctx.fillStyle = 'rgba(47,185,245,0.55)';
      const lx = Math.max(HEAD_W, this.x(song.loopStart));
      ctx.fillRect(lx, RULER_H - 6, Math.max(2, this.x(song.loopEnd) - lx), 5);
    }
    ctx.font = '10px system-ui, sans-serif';
    const every = barPx >= 34 ? 1 : barPx >= 16 ? 2 : barPx >= 8 ? 4 : 8;
    for (let b = Math.max(0, Math.floor(t0 / BAR)); b * BAR <= t1; b++) {
      const x = this.x(b * BAR);
      if (x < HEAD_W - 1) continue;
      ctx.fillStyle = 'rgba(255,255,255,0.25)';
      ctx.fillRect(Math.round(x), b % every === 0 ? 4 : RULER_H - 7, 1, b % every === 0 ? RULER_H - 4 : 7);
      if (b % every === 0) {
        ctx.fillStyle = cDim;
        ctx.fillText(String(b + 1), x + 4, 10);
      }
    }
    ctx.fillStyle = '#0f1116';
    ctx.fillRect(0, 0, HEAD_W - 1, RULER_H - 1);
    // playhead
    if (this._play >= 0) {
      const x = this.x(this._play);
      if (x >= HEAD_W && x <= W) {
        ctx.fillStyle = '#fff';
        ctx.fillRect(Math.round(x), 0, 1, H);
        ctx.beginPath();
        ctx.moveTo(x - 5, 0);
        ctx.lineTo(x + 6, 0);
        ctx.lineTo(x + 0.5, 7);
        ctx.fill();
      }
    }
    // selection zone
    const d = this.drag;
    if (d && d.mode === 'band') {
      ctx.strokeStyle = 'rgba(255,255,255,0.8)';
      ctx.fillStyle = 'rgba(255,255,255,0.08)';
      const x = Math.min(d.x0, d.x1), y = Math.min(d.y0, d.y1), w = Math.abs(d.x1 - d.x0), h = Math.abs(d.y1 - d.y0);
      ctx.fillRect(x, y, w, h);
      ctx.strokeRect(x + 0.5, y + 0.5, w, h);
    }
  }
}
