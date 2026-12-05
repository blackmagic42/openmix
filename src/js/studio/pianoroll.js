// OpenMix Studio: the PIANO ROLL. A canvas editor for the notes of one channel
// of a pattern: draw, move, resize, delete, select, copy / paste, duplicate,
// transpose, velocities, snap, zoom and scroll. The notes of the other
// channels show as ghosts. It edits the pattern's note objects directly
// ({ c, t, d, p, v }: channel, tick, length, pitch, velocity) and calls
// onChange() after every edit; the owner (studio.js) saves and tells the
// engine.
//
// Mouse: click = new note (drag to place it), drag a note = move, drag its
// right end = resize, right click / right drag = delete, Ctrl or Shift + drag
// on the grid = select a zone, wheel = scroll (Shift: sideways), Ctrl + wheel
// = zoom in time, Alt + wheel = zoom in pitch. The owner's current tool
// changes the left button: draw (above), paint (drag = a row of notes),
// slice (click a note = cut it there), delete, select (drag = a zone).
// Keys: Delete, Ctrl+A / C / X / V, Ctrl+D or Ctrl+B (duplicate), Ctrl+Q or
// Ctrl+U (quantize to the snap), arrows (transpose, nudge; Shift or Ctrl =
// an octave), Ctrl+Z / Y.

import { TPB, BAR, STEP } from './project.js';

const KEY_W = 46;      // keyboard strip
const RULER_H = 16;    // bars ruler
const VEL_H = 54;      // velocity lane
const LOW = 12;        // lowest pitch shown (C0)
const HIGH = 119;      // highest pitch shown (B8)
const BLACK = [false, true, false, true, false, false, true, false, true, false, true, false];
const NOTE_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];

export const pitchName = (p) => `${NOTE_NAMES[p % 12]}${Math.floor(p / 12) - 1}`;

export class PianoRoll {
  /**
   * host: the element the canvas fills. opts: onChange(), onAudition(pitch, velocity),
   * onLocate(tick), onUndo(), onRedo(), getPlayTick() (-1 when stopped), getTool().
   */
  constructor(host, opts = {}) {
    this.host = host;
    this.opts = opts;
    this.canvas = document.createElement('canvas');
    this.canvas.tabIndex = 0;
    this.canvas.className = 'st-canvas';
    host.appendChild(this.canvas);
    this.ctx = this.canvas.getContext('2d');
    this.notes = [];          // the pattern's notes (every channel)
    this.channel = 0;
    this.colors = [];
    this.length = 2 * BAR;    // pattern length, ticks
    this.snap = STEP;
    this.ghosts = true;
    this.pxTick = 0.3;        // horizontal zoom
    this.rowH = 12;           // vertical zoom
    this.scrollX = 0;         // ticks
    this.scrollY = 0;         // px
    this.sel = new Set();     // selected note objects
    this.lastDur = STEP;
    this.lastVel = 100;
    this.clip = [];           // copied notes (relative)
    this.drag = null;
    this.hoverTick = 0;
    this._dirty = true;
    this._centered = false;
    this._wire();
    new ResizeObserver(() => { this._fit(); this.redraw(); }).observe(host);
    this._fit();
  }

  /** What is edited: the pattern's notes, the channel, its colour, the pattern's length. */
  setData({ notes, channel, colors, length }) {
    const other = notes !== this.notes || channel !== this.channel;
    if (length !== this.length) this._fitted = false;  // a new length: shown whole again
    this.notes = notes;
    this.channel = channel;
    this.colors = colors || [];
    this.length = length;
    if (other) {
      this.sel.clear();
      this._centerOnNotes();
    }
    this.redraw();
  }

  setSnap(ticks) { this.snap = Math.max(1, ticks | 0); this.redraw(); }
  redraw() { this._dirty = true; }

  // ---- geometry ----
  get W() { return this.canvas.clientWidth; }
  get H() { return this.canvas.clientHeight; }
  get gridH() { return Math.max(0, this.H - RULER_H - VEL_H); }
  x(tick) { return KEY_W + (tick - this.scrollX) * this.pxTick; }
  tickAt(px) { return this.scrollX + (px - KEY_W) / this.pxTick; }
  y(pitch) { return RULER_H + (HIGH - pitch) * this.rowH - this.scrollY; }
  pitchAt(py) { return HIGH - Math.floor((py - RULER_H + this.scrollY) / this.rowH); }
  snapTick(t, free) { return free ? Math.round(t) : Math.round(t / this.snap) * this.snap; }
  floorTick(t, free) { return free ? Math.floor(t) : Math.floor(t / this.snap) * this.snap; }
  _mine() { return this.notes.filter((n) => n.c === this.channel); }

  _fit() {
    const dpr = window.devicePixelRatio || 1;
    const w = Math.max(1, Math.round(this.host.clientWidth * dpr));
    const h = Math.max(1, Math.round(this.host.clientHeight * dpr));
    if (this.canvas.width !== w || this.canvas.height !== h) {
      this.canvas.width = w;
      this.canvas.height = h;
    }
    this._clampScroll();
  }

  _clampScroll() {
    const maxY = Math.max(0, (HIGH - LOW + 1) * this.rowH - this.gridH);
    this.scrollY = Math.min(maxY, Math.max(0, this.scrollY));
    const maxX = Math.max(0, this.length + 2 * BAR - (this.W - KEY_W) / this.pxTick);
    this.scrollX = Math.min(maxX, Math.max(0, this.scrollX));
  }

  // Horizontal zoom at which the whole pattern fills the width.
  _fitLength() {
    const room = this.W - KEY_W - 16;
    if (room <= 0 || !(this.length > 0)) return;
    this.pxTick = Math.min(3, Math.max(0.04, room / this.length));
    this.scrollX = 0;
    this._fitted = true;
  }

  // Shows the channel's notes (or the middle of the keyboard when it has none).
  _centerOnNotes() {
    const mine = this._mine();
    let mid = 60;
    if (mine.length) mid = Math.round((Math.min(...mine.map((n) => n.p)) + Math.max(...mine.map((n) => n.p))) / 2);
    this.scrollY = (HIGH - mid) * this.rowH - this.gridH / 2;
    this._clampScroll();
    this._centered = this.gridH > 0;
  }

  _noteAt(px, py) {
    if (px < KEY_W || py < RULER_H || py > this.H - VEL_H) return null;
    const pitch = this.pitchAt(py);
    const tick = this.tickAt(px);
    const mine = this._mine();
    for (let i = mine.length - 1; i >= 0; i--) {
      const n = mine[i];
      if (n.p === pitch && tick >= n.t && tick < n.t + Math.max(n.d, 3 / this.pxTick)) return n;
    }
    return null;
  }

  // ---- editing ----
  _changed() {
    this.redraw();
    if (this.opts.onChange) this.opts.onChange();
  }
  _audition(pitch, vel = this.lastVel) {
    if (this.opts.onAudition) this.opts.onAudition(pitch, vel / 127);
  }
  _remove(set) {
    if (!set.size) return;
    for (let i = this.notes.length - 1; i >= 0; i--) if (set.has(this.notes[i])) this.notes.splice(i, 1);
    for (const n of set) this.sel.delete(n);
  }

  _wire() {
    const c = this.canvas;
    c.addEventListener('contextmenu', (e) => e.preventDefault());
    c.addEventListener('pointerdown', (e) => this._down(e));
    c.addEventListener('pointermove', (e) => this._move(e));
    c.addEventListener('pointerup', (e) => this._up(e));
    c.addEventListener('pointercancel', (e) => this._up(e));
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
    if (py < RULER_H) {  // ruler: move the playhead
      if (px >= KEY_W && this.opts.onLocate) this.opts.onLocate(Math.max(0, Math.min(this.length - 1, this.floorTick(this.tickAt(px), free))));
      return;
    }
    if (px < KEY_W) {  // keyboard: listen to a note
      if (py <= this.H - VEL_H) this._audition(Math.min(HIGH, Math.max(LOW, this.pitchAt(py))));
      return;
    }
    if (py > this.H - VEL_H) {  // velocity lane
      this.drag = { mode: 'vel', changed: false };
      this._setVelAt(px, py);
      return;
    }
    const hit = this._noteAt(px, py);
    const tool = this.opts.getTool ? this.opts.getTool() : 'draw';
    if (hit && tool === 'slice' && e.button === 0) {  // cut the note at the pointer
      const at = this.snapTick(this.tickAt(px), free);
      if (at > hit.t && at < hit.t + hit.d) {
        this.notes.push({ c: hit.c, t: at, d: hit.t + hit.d - at, p: hit.p, v: hit.v });
        hit.d = at - hit.t;
        this._changed();
      }
      return;
    }
    if (e.button === 2 || tool === 'delete') {  // delete, and keep deleting while dragging
      this.drag = { mode: 'erase', changed: false };
      if (hit) {
        this._remove(new Set([hit]));
        this.drag.changed = true;
        this.redraw();
      }
      return;
    }
    if (hit) {
      if (e.ctrlKey || e.shiftKey) {
        if (this.sel.has(hit)) this.sel.delete(hit); else this.sel.add(hit);
      } else if (!this.sel.has(hit)) {
        this.sel = new Set([hit]);
      }
      const nearEnd = px > this.x(hit.t + hit.d) - 6 && hit.d * this.pxTick > 10;
      this.lastDur = hit.d;
      this.lastVel = hit.v;
      this.drag = {
        mode: nearEnd ? 'resize' : 'move', tick0: this.tickAt(px), pitch0: this.pitchAt(py), changed: false,
        start: [...this.sel].map((n) => ({ n, t: n.t, d: n.d, p: n.p }))
      };
      this._audition(hit.p, hit.v);
      this.redraw();
      return;
    }
    if (tool === 'select' || tool === 'slice' || tool === 'mute' || e.ctrlKey || e.shiftKey) {  // select a zone
      this.drag = { mode: 'band', x0: px, y0: py, x1: px, y1: py, add: new Set(e.ctrlKey || e.shiftKey ? this.sel : []) };
      return;
    }
    // a new note, which the drag then places
    const pitch = Math.min(HIGH, Math.max(LOW, this.pitchAt(py)));
    const t = Math.max(0, Math.min(this.length - 1, this.floorTick(this.tickAt(px), free)));
    const n = { c: this.channel, t, d: Math.max(1, this.lastDur), p: pitch, v: this.lastVel };
    this.notes.push(n);
    this.sel = new Set([n]);
    this.drag = tool === 'paint'
      ? { mode: 'paint', next: t + Math.max(this.snap, n.d), changed: true }
      : { mode: 'move', tick0: this.tickAt(px), pitch0: pitch, changed: true, start: [{ n, t: n.t, d: n.d, p: n.p }] };
    this._audition(pitch);
    this.redraw();
  }

  _move(e) {
    const { px, py } = this._pos(e);
    this.hoverTick = Math.max(0, this.tickAt(px));
    const d = this.drag;
    if (!d) {
      const hit = this._noteAt(px, py);
      this.canvas.style.cursor = hit && px > this.x(hit.t + hit.d) - 6 && hit.d * this.pxTick > 10 ? 'ew-resize' : 'default';
      return;
    }
    const free = e.altKey;
    if (d.mode === 'vel') {
      this._setVelAt(px, py);
    } else if (d.mode === 'erase') {
      const hit = this._noteAt(px, py);
      if (hit) {
        this._remove(new Set([hit]));
        d.changed = true;
        this.redraw();
      }
    } else if (d.mode === 'paint') {
      // a row of notes: one more each time the pointer passes the end of the last one
      while (this.tickAt(px) >= d.next && d.next < this.length) {
        const pitch = Math.min(HIGH, Math.max(LOW, this.pitchAt(py)));
        const n = { c: this.channel, t: d.next, d: Math.max(1, this.lastDur), p: pitch, v: this.lastVel };
        this.notes.push(n);
        this.sel.add(n);
        d.next += Math.max(this.snap, n.d);
        this.redraw();
      }
    } else if (d.mode === 'band') {
      d.x1 = px;
      d.y1 = py;
      const t0 = this.tickAt(Math.min(d.x0, d.x1)), t1 = this.tickAt(Math.max(d.x0, d.x1));
      const pHi = this.pitchAt(Math.min(d.y0, d.y1)), pLo = this.pitchAt(Math.max(d.y0, d.y1));
      this.sel = new Set(d.add);
      for (const n of this._mine()) if (n.t < t1 && n.t + n.d > t0 && n.p >= pLo && n.p <= pHi) this.sel.add(n);
      this.redraw();
    } else if (d.mode === 'move') {
      const dt = this.snapTick(this.tickAt(px) - d.tick0, free);
      const dp = this.pitchAt(py) - d.pitch0;
      const first = d.start[0];
      let moved = false;
      for (const s of d.start) {
        const t = Math.max(0, Math.min(this.length - 1, s.t + dt));
        const p = Math.max(LOW, Math.min(HIGH, s.p + dp));
        if (t !== s.n.t || p !== s.n.p) moved = true;
        s.n.t = t;
        s.n.p = p;
      }
      if (moved) {
        if (first.n.p !== d.heard) {
          d.heard = first.n.p;
          this._audition(first.n.p, first.n.v);
        }
        d.changed = true;
        this.redraw();
      }
    } else if (d.mode === 'resize') {
      const dt = this.snapTick(this.tickAt(px) - d.tick0, free);
      for (const s of d.start) s.n.d = Math.max(free ? 1 : Math.min(this.snap, s.d), s.d + dt);
      this.lastDur = d.start[0].n.d;
      d.changed = true;
      this.redraw();
    }
  }

  _up(e) {
    const d = this.drag;
    this.drag = null;
    try { this.canvas.releasePointerCapture(e.pointerId); } catch { /* not captured */ }
    if (!d) return;
    if (d.mode === 'band') this.redraw();
    else if (d.changed) this._changed();
  }

  _setVelAt(px, py) {
    const v = Math.max(1, Math.min(127, Math.round((1 - (py - (this.H - VEL_H) - 4) / (VEL_H - 8)) * 127)));
    const tick = this.tickAt(px);
    const pool = this.sel.size ? [...this.sel] : this._mine();
    let best = null;
    for (const n of pool) {
      const dist = Math.abs(n.t - tick);
      if (dist * this.pxTick <= 8 && (!best || dist < Math.abs(best.t - tick))) best = n;
    }
    if (!best) return;
    // (the notes that start together change together)
    for (const n of pool) if (n.t === best.t) n.v = v;
    this.lastVel = v;
    if (this.drag) this.drag.changed = true;
    this.redraw();
  }

  _wheel(e) {
    e.preventDefault();
    const { px } = this._pos(e);
    if (e.ctrlKey) {
      const at = this.tickAt(px);
      this.pxTick = Math.min(3, Math.max(0.04, this.pxTick * (e.deltaY > 0 ? 1 / 1.2 : 1.2)));
      this.scrollX = at - (px - KEY_W) / this.pxTick;
    } else if (e.altKey) {
      const mid = this.pitchAt(RULER_H + this.gridH / 2);
      this.rowH = Math.min(26, Math.max(6, this.rowH + (e.deltaY > 0 ? -1 : 1)));
      this.scrollY = (HIGH - mid) * this.rowH - this.gridH / 2;
    } else if (e.shiftKey || Math.abs(e.deltaX) > Math.abs(e.deltaY)) {
      this.scrollX += (e.deltaX || e.deltaY) / this.pxTick;
    } else {
      this.scrollY += e.deltaY;
    }
    this._clampScroll();
    this.redraw();
  }

  _key(e) {
    const ctrl = e.ctrlKey || e.metaKey;
    const k = e.key;
    let handled = true;
    if (k === 'Delete' || k === 'Backspace') {
      if (this.sel.size) {
        this._remove(new Set(this.sel));
        this._changed();
      }
    } else if (ctrl && (k === 'a' || k === 'A')) {
      this.sel = new Set(this._mine());
      this.redraw();
    } else if (ctrl && (k === 'c' || k === 'C' || k === 'x' || k === 'X')) {
      if (this.sel.size) {
        const t0 = Math.min(...[...this.sel].map((n) => n.t));
        this.clip = [...this.sel].map((n) => ({ t: n.t - t0, d: n.d, p: n.p, v: n.v }));
        if (k === 'x' || k === 'X') {
          this._remove(new Set(this.sel));
          this._changed();
        }
      }
    } else if (ctrl && (k === 'v' || k === 'V')) {
      this._paste(this.floorTick(this.hoverTick));
    } else if (ctrl && (k === 'q' || k === 'Q' || k === 'u' || k === 'U')) {
      // quantize: the starts go to the nearest line of the snap
      const pool = this.sel.size ? [...this.sel] : this._mine();
      for (const n of pool) n.t = Math.max(0, Math.min(this.length - 1, Math.round(n.t / this.snap) * this.snap));
      if (pool.length) this._changed();
    } else if (ctrl && (k === 'd' || k === 'D' || k === 'b' || k === 'B')) {
      if (this.sel.size) {
        const arr = [...this.sel];
        const t0 = Math.min(...arr.map((n) => n.t)), t1 = Math.max(...arr.map((n) => n.t + n.d));
        const span = Math.max(this.snap, Math.ceil((t1 - t0) / this.snap) * this.snap);
        this.clip = arr.map((n) => ({ t: n.t - t0, d: n.d, p: n.p, v: n.v }));
        this._paste(t0 + span);
      }
    } else if (ctrl && (k === 'z' || k === 'Z')) {
      if (e.shiftKey) { if (this.opts.onRedo) this.opts.onRedo(); } else if (this.opts.onUndo) this.opts.onUndo();
    } else if (ctrl && (k === 'y' || k === 'Y')) {
      if (this.opts.onRedo) this.opts.onRedo();
    } else if (k === 'ArrowUp' || k === 'ArrowDown') {
      const dp = (k === 'ArrowUp' ? 1 : -1) * (e.shiftKey || ctrl ? 12 : 1);
      if (this.sel.size) {
        for (const n of this.sel) n.p = Math.max(LOW, Math.min(HIGH, n.p + dp));
        this._audition([...this.sel][0].p);
        this._changed();
      }
    } else if (k === 'ArrowLeft' || k === 'ArrowRight') {
      const dt = (k === 'ArrowRight' ? 1 : -1) * (e.shiftKey ? TPB : this.snap);
      if (this.sel.size) {
        for (const n of this.sel) n.t = Math.max(0, Math.min(this.length - 1, n.t + dt));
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

  _paste(at) {
    if (!this.clip.length) return;
    const added = [];
    for (const c of this.clip) {
      const t = at + c.t;
      if (t >= this.length) continue;
      const n = { c: this.channel, t, d: c.d, p: c.p, v: c.v };
      this.notes.push(n);
      added.push(n);
    }
    if (!added.length) return;
    this.sel = new Set(added);
    this._changed();
  }

  // ---- drawing ----
  /** Called every animation frame by the owner while the Studio is shown. */
  frame() {
    const play = this.opts.getPlayTick ? this.opts.getPlayTick() : -1;
    if (play !== this._play) {
      this._play = play;
      this._dirty = true;
    }
    if (!this._dirty) return;
    this._dirty = false;
    if (!this._fitted && this.W > KEY_W + 16) this._fitLength();
    if (!this._centered && this.gridH > 0) this._centerOnNotes();
    this._draw();
  }

  _draw() {
    const ctx = this.ctx;
    const dpr = this.canvas.width / Math.max(1, this.W);
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    const W = this.W, H = this.H, gH = this.gridH;
    ctx.clearRect(0, 0, W, H);
    const color = this.colors[this.channel] || '#2fb9f5';
    // rows
    ctx.save();
    ctx.beginPath();
    ctx.rect(0, RULER_H, W, gH);
    ctx.clip();
    for (let p = HIGH; p >= LOW; p--) {
      const y = this.y(p);
      if (y > RULER_H + gH || y + this.rowH < RULER_H) continue;
      const black = BLACK[p % 12];
      ctx.fillStyle = black ? '#0d1017' : '#131722';
      ctx.fillRect(KEY_W, y, W - KEY_W, this.rowH);
      ctx.fillStyle = p % 12 === 0 ? 'rgba(255,255,255,0.13)' : 'rgba(255,255,255,0.035)';
      ctx.fillRect(KEY_W, y + this.rowH - 1, W - KEY_W, 1);
      // keyboard
      ctx.fillStyle = black ? '#1b2030' : '#c9cfdd';
      ctx.fillRect(0, y, KEY_W - 1, this.rowH - 1);
      if (p % 12 === 0 && this.rowH >= 9) {
        ctx.fillStyle = '#10131a';
        ctx.font = '9px sans-serif';
        ctx.fillText(pitchName(p), 22, y + this.rowH - 3);
      }
    }
    // time grid
    const t0 = Math.max(0, Math.floor(this.tickAt(KEY_W) / this.snap) * this.snap);
    const t1 = this.tickAt(W);
    const fine = this.snap * this.pxTick >= 6 ? this.snap : (STEP * this.pxTick >= 6 ? STEP : TPB);
    for (let t = Math.floor(t0 / fine) * fine; t <= t1; t += fine) {
      const x = Math.round(this.x(t)) + 0.5;
      if (x < KEY_W) continue;
      ctx.strokeStyle = t % BAR === 0 ? 'rgba(255,255,255,0.32)' : (t % TPB === 0 ? 'rgba(255,255,255,0.14)' : 'rgba(255,255,255,0.055)');
      ctx.beginPath();
      ctx.moveTo(x, RULER_H);
      ctx.lineTo(x, RULER_H + gH);
      ctx.stroke();
    }
    // beyond the pattern
    const xe = this.x(this.length);
    if (xe < W) {
      ctx.fillStyle = 'rgba(0,0,0,0.5)';
      ctx.fillRect(Math.max(KEY_W, xe), RULER_H, W - Math.max(KEY_W, xe), gH);
    }
    // notes: the other channels' as ghosts, then this channel's
    const drawNote = (n, mine) => {
      const x = this.x(n.t), w = Math.max(3, n.d * this.pxTick - 1), y = this.y(n.p);
      if (x + w < KEY_W || x > W || y > RULER_H + gH || y + this.rowH < RULER_H) return;
      if (!mine) {
        ctx.fillStyle = 'rgba(255,255,255,0.10)';
        ctx.fillRect(x, y + 2, w, this.rowH - 4);
        return;
      }
      ctx.globalAlpha = 0.45 + 0.55 * (n.v / 127);
      ctx.fillStyle = color;
      ctx.fillRect(x, y + 1, w, this.rowH - 2);
      ctx.globalAlpha = 1;
      ctx.fillStyle = 'rgba(0,0,0,0.35)';
      ctx.fillRect(x, y + 1, 2, this.rowH - 2);
      if (this.sel.has(n)) {
        ctx.strokeStyle = '#fff';
        ctx.lineWidth = 1.5;
        ctx.strokeRect(x + 0.5, y + 1.5, w - 1, this.rowH - 3);
        ctx.lineWidth = 1;
      }
    };
    if (this.ghosts) for (const n of this.notes) if (n.c !== this.channel) drawNote(n, false);
    for (const n of this.notes) if (n.c === this.channel) drawNote(n, true);
    // the keyboard hides what scrolls under it
    ctx.restore();
    // ruler
    ctx.fillStyle = '#0b0d13';
    ctx.fillRect(0, 0, W, RULER_H);
    ctx.fillStyle = '#8b94ab';
    ctx.font = '10px sans-serif';
    for (let t = Math.floor(t0 / TPB) * TPB; t <= t1; t += TPB) {
      const x = this.x(t);
      if (x < KEY_W - 1) continue;
      if (t % BAR === 0) ctx.fillText(String(t / BAR + 1), x + 3, 11);
      else if (TPB * this.pxTick > 26) ctx.fillText(`${Math.floor(t / BAR) + 1}.${(t % BAR) / TPB + 1}`, x + 3, 11);
      ctx.fillRect(Math.round(x), t % BAR === 0 ? 0 : RULER_H - 5, 1, t % BAR === 0 ? RULER_H : 5);
    }
    // velocity lane
    const vy = H - VEL_H;
    ctx.fillStyle = '#0b0d13';
    ctx.fillRect(0, vy, W, VEL_H);
    ctx.fillStyle = 'rgba(255,255,255,0.08)';
    ctx.fillRect(0, vy, W, 1);
    ctx.save();
    ctx.beginPath();
    ctx.rect(KEY_W, vy, W - KEY_W, VEL_H);
    ctx.clip();
    for (const n of this._mine()) {
      const x = this.x(n.t);
      if (x < KEY_W - 4 || x > W) continue;
      const h = (n.v / 127) * (VEL_H - 8);
      ctx.fillStyle = this.sel.has(n) ? '#fff' : color;
      ctx.fillRect(x, H - 4 - h, 3, h);
      ctx.fillRect(x - 1, H - 6 - h, 5, 3);
    }
    ctx.restore();
    // playhead
    if (this._play >= 0) {
      const x = this.x(this._play);
      if (x >= KEY_W && x <= W) {
        ctx.fillStyle = '#fff';
        ctx.fillRect(Math.round(x), 0, 1, H);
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
