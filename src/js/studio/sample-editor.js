// OpenMix Studio: the SAMPLE EDITOR. The waveform of a sample channel's
// source, on which the part that plays is set by hand: drag the start and end
// markers (they land on a zero crossing, so the cut does not click; Alt =
// exactly where the pointer is), drag the two fade handles at the top, click
// the waveform to hear the result, double click to keep the whole sound.
// Wheel = scroll, Ctrl + wheel = zoom on the pointer.
//
// It changes the channel's `edit` object (sample.js) and calls onInput()
// while a handle moves (the display only) and onChange() when it is released
// (the owner then renders the sound again and hands it to the engine).

import { buildPeaks, editRange, nearestZeroCrossing, formatTime, PEAK_BUCKET, MIN_FRAMES } from './sample.js';

const RULER_H = 18;
const HANDLE = 7;     // px around a marker that grab it
const FADE_H = 16;    // height of the strip where the fade handles sit

export class SampleEditor {
  /** host: the element the canvas fills. opts: onInput(), onChange(), onAudition(). */
  constructor(host, opts = {}) {
    this.host = host;
    this.opts = opts;
    this.canvas = document.createElement('canvas');
    this.canvas.tabIndex = 0;
    this.canvas.className = 'st-canvas';
    host.appendChild(this.canvas);
    this.ctx = this.canvas.getContext('2d');
    this.src = null;      // the source AudioBuffer
    this.edit = null;     // the channel's edit (changed in place)
    this.color = '#2fb9f5';
    this.name = '';
    this.empty = '';      // text shown when there is nothing to edit
    this.peaks = null;
    this.f0 = 0;          // first frame shown
    this.fpp = 1;         // frames per pixel
    this.drag = null;
    this._dirty = true;
    this._fitted = false;
    this._wire();
    new ResizeObserver(() => { this._fit(); this.redraw(); }).observe(host);
    this._fit();
  }

  /** What is edited: { buffer, edit, color, name }, or { empty: text } when there is nothing. */
  setSample({ buffer = null, edit = null, color, name = '', empty = '' } = {}) {
    if (buffer !== this.src) {
      this.src = buffer;
      this.peaks = null;
      this._fitted = false;
    }
    this.edit = edit;
    if (color) this.color = color;
    this.name = name;
    this.empty = empty;
    this.redraw();
  }
  redraw() { this._dirty = true; }

  get W() { return this.canvas.clientWidth; }
  get H() { return this.canvas.clientHeight; }
  x(frame) { return (frame - this.f0) / this.fpp; }
  frameAt(px) { return this.f0 + px * this.fpp; }

  _fit() {
    const dpr = window.devicePixelRatio || 1;
    const w = Math.max(1, Math.round(this.host.clientWidth * dpr));
    const h = Math.max(1, Math.round(this.host.clientHeight * dpr));
    if (this.canvas.width !== w || this.canvas.height !== h) {
      this.canvas.width = w;
      this.canvas.height = h;
    }
  }
  _fitAll() {
    if (!this.src || this.W < 20) return;
    this.fpp = Math.max(0.05, this.src.length / (this.W - 16));
    this.f0 = -8 * this.fpp;
    this._fitted = true;
  }
  _clampView() {
    if (!this.src) return;
    const span = this.W * this.fpp;
    const pad = 8 * this.fpp;
    this.f0 = Math.min(Math.max(this.f0, -pad), Math.max(-pad, this.src.length + pad - span));
  }

  _wire() {
    const c = this.canvas;
    c.addEventListener('contextmenu', (e) => e.preventDefault());
    c.addEventListener('pointerdown', (e) => this._down(e));
    c.addEventListener('pointermove', (e) => this._move(e));
    c.addEventListener('pointerup', (e) => this._up(e));
    c.addEventListener('pointercancel', (e) => this._up(e));
    c.addEventListener('dblclick', () => {
      if (!this.src || !this.edit) return;
      this.edit.start = 0;
      this.edit.end = 1;
      this.redraw();
      if (this.opts.onChange) this.opts.onChange();
    });
    c.addEventListener('wheel', (e) => {
      if (!this.src) return;
      e.preventDefault();
      const r = c.getBoundingClientRect();
      const px = e.clientX - r.left;
      if (e.ctrlKey) {
        const at = this.frameAt(px);
        const max = Math.max(1, this.src.length / Math.max(50, this.W - 16));
        this.fpp = Math.min(max, Math.max(0.05, this.fpp * (e.deltaY > 0 ? 1.25 : 1 / 1.25)));
        this.f0 = at - px * this.fpp;
      } else {
        this.f0 += (e.deltaX || e.deltaY) * this.fpp;
      }
      this._clampView();
      this.redraw();
    }, { passive: false });
  }

  // What is under the pointer: 'start' | 'end' | 'fadeIn' | 'fadeOut' | 'body' | null
  _hit(px, py) {
    if (!this.src || !this.edit || py < RULER_H) return null;
    const [a, b] = editRange(this.src, this.edit);
    const xa = this.x(a), xb = this.x(b);
    const rate = this.src.sampleRate;
    if (py < RULER_H + FADE_H) {
      const xi = this.x(a + (this.edit.fadeIn || 0) * rate), xo = this.x(b - (this.edit.fadeOut || 0) * rate);
      if (Math.abs(px - xo) <= HANDLE + 1) return 'fadeOut';
      if (Math.abs(px - xi) <= HANDLE + 1) return 'fadeIn';
    }
    if (Math.abs(px - xa) <= HANDLE) return 'start';
    if (Math.abs(px - xb) <= HANDLE) return 'end';
    return px > xa && px < xb ? 'body' : 'outside';
  }

  _down(e) {
    if (!this.src || !this.edit || e.button !== 0) return;
    const r = this.canvas.getBoundingClientRect();
    const px = e.clientX - r.left, py = e.clientY - r.top;
    this.canvas.focus();
    this.canvas.setPointerCapture(e.pointerId);
    this.drag = { what: this._hit(px, py), x0: px, moved: false };
  }

  _move(e) {
    const r = this.canvas.getBoundingClientRect();
    const px = e.clientX - r.left, py = e.clientY - r.top;
    const d = this.drag;
    if (!d) {
      const h = this._hit(px, py);
      this.canvas.style.cursor = h === 'start' || h === 'end' ? 'ew-resize' : (h === 'fadeIn' || h === 'fadeOut' ? 'col-resize' : (h === 'body' ? 'pointer' : 'default'));
      return;
    }
    if (Math.abs(px - d.x0) > 2) d.moved = true;
    if (!d.moved || !d.what || d.what === 'body' || d.what === 'outside') return;
    const src = this.src, edit = this.edit, len = src.length, rate = src.sampleRate;
    let frame = Math.min(len, Math.max(0, this.frameAt(px)));
    const [a, b] = editRange(src, edit);
    if (d.what === 'start' || d.what === 'end') {
      // on a zero crossing unless Alt is held (or the view is zoomed to single frames)
      if (!e.altKey && frame > 0 && frame < len) frame = nearestZeroCrossing(src, frame, Math.max(8, Math.round(6 * this.fpp)));
      if (d.what === 'start') edit.start = Math.min(frame, b - MIN_FRAMES) / len;
      else edit.end = Math.max(frame, a + MIN_FRAMES) / len;
      if (edit.start < 0) edit.start = 0;
      if (edit.end > 1) edit.end = 1;
    } else if (d.what === 'fadeIn') {
      edit.fadeIn = Math.max(0, Math.min(frame - a, b - a) / rate);
    } else if (d.what === 'fadeOut') {
      edit.fadeOut = Math.max(0, Math.min(b - frame, b - a) / rate);
    }
    this.redraw();
    if (this.opts.onInput) this.opts.onInput();
  }

  _up(e) {
    const d = this.drag;
    this.drag = null;
    try { this.canvas.releasePointerCapture(e.pointerId); } catch { /* not captured */ }
    if (!d) return;
    if (!d.moved) {
      if (d.what === 'body' && this.opts.onAudition) this.opts.onAudition();
    } else if (d.what && d.what !== 'body' && d.what !== 'outside' && this.opts.onChange) {
      this.opts.onChange();
    }
  }

  /** Called every animation frame by the owner while the editor is shown. */
  frame() {
    if (!this._dirty) return;
    this._dirty = false;
    if (!this._fitted) this._fitAll();
    this._draw();
  }

  _draw() {
    const ctx = this.ctx;
    const dpr = this.canvas.width / Math.max(1, this.W);
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    const W = this.W, H = this.H;
    ctx.clearRect(0, 0, W, H);
    ctx.fillStyle = '#0c0e12';
    ctx.fillRect(0, 0, W, H);
    ctx.font = '10.5px system-ui, sans-serif';
    ctx.textBaseline = 'middle';
    if (!this.src || !this.edit) {
      ctx.fillStyle = '#7d8596';
      ctx.textAlign = 'center';
      ctx.fillText(this.empty || '', W / 2, H / 2);
      ctx.textAlign = 'left';
      return;
    }
    const src = this.src, edit = this.edit, len = src.length, rate = src.sampleRate;
    if (!this.peaks) this.peaks = buildPeaks(src);
    const [a, b] = editRange(src, edit);
    const xa = this.x(a), xb = this.x(b);
    const top = RULER_H, mid = top + (H - top) / 2, amp = (H - top) / 2 - 4;
    // the part that plays
    ctx.fillStyle = '#12151b';
    ctx.fillRect(Math.max(0, xa), top, Math.min(W, xb) - Math.max(0, xa), H - top);
    // waveform: min / max per pixel (from the peaks, or from the samples when zoomed in)
    const { min, max, left, right } = this.peaks;
    for (let px = 0; px < W; px++) {
      const f1 = Math.floor(this.frameAt(px)), f2 = Math.floor(this.frameAt(px + 1));
      if (f2 < 0 || f1 >= len) continue;
      let lo = 1, hi = -1;
      if (this.fpp >= PEAK_BUCKET) {
        const k1 = Math.max(0, Math.floor(f1 / PEAK_BUCKET)), k2 = Math.min(min.length - 1, Math.floor(f2 / PEAK_BUCKET));
        for (let k = k1; k <= k2; k++) {
          if (min[k] < lo) lo = min[k];
          if (max[k] > hi) hi = max[k];
        }
      } else {
        const i1 = Math.max(0, f1), i2 = Math.min(len - 1, Math.max(f1, f2));
        for (let i = i1; i <= i2; i++) {
          const v = right ? (left[i] + right[i]) * 0.5 : left[i];
          if (v < lo) lo = v;
          if (v > hi) hi = v;
        }
      }
      if (hi < lo) continue;
      const inside = px >= xa && px <= xb;
      // (the fades and the gain, as they will sound)
      let g = 1;
      if (inside) {
        const f = this.frameAt(px);
        const fi = (edit.fadeIn || 0) * rate, fo = (edit.fadeOut || 0) * rate;
        if (fi > 0 && f - a < fi) g = Math.max(0, (f - a) / fi);
        if (fo > 0 && b - f < fo) g = Math.min(g, Math.max(0, (b - f) / fo));
      }
      ctx.fillStyle = inside ? this.color : '#3a4050';
      ctx.globalAlpha = inside ? 0.95 : 0.6;
      const y1 = mid - hi * amp * g, y2 = mid - lo * amp * g;
      ctx.fillRect(px, y1, 1, Math.max(1, y2 - y1));
    }
    ctx.globalAlpha = 1;
    ctx.fillStyle = 'rgba(255,255,255,0.12)';
    ctx.fillRect(0, Math.round(mid), W, 1);
    // fades
    const xi = this.x(a + (edit.fadeIn || 0) * rate), xo = this.x(b - (edit.fadeOut || 0) * rate);
    ctx.strokeStyle = 'rgba(255,255,255,0.75)';
    ctx.lineWidth = 1;
    ctx.beginPath();
    ctx.moveTo(xa, H - 2);
    ctx.lineTo(xi, top + FADE_H / 2);
    ctx.lineTo(xo, top + FADE_H / 2);
    ctx.lineTo(xb, H - 2);
    ctx.stroke();
    for (const x of [xi, xo]) {
      ctx.fillStyle = '#fff';
      ctx.fillRect(x - 4, top + FADE_H / 2 - 4, 8, 8);
      ctx.fillStyle = '#0c0e12';
      ctx.fillRect(x - 2, top + FADE_H / 2 - 2, 4, 4);
    }
    // start / end markers
    const marker = (x, label, right2) => {
      ctx.fillStyle = '#fff';
      ctx.fillRect(Math.round(x) - (right2 ? 1 : 0), top, 1.5, H - top);
      ctx.beginPath();
      if (right2) { ctx.moveTo(x, H - 16); ctx.lineTo(x - 14, H - 16); ctx.lineTo(x - 14, H - 2); ctx.lineTo(x, H - 2); } else { ctx.moveTo(x, H - 16); ctx.lineTo(x + 14, H - 16); ctx.lineTo(x + 14, H - 2); ctx.lineTo(x, H - 2); }
      ctx.fill();
      ctx.fillStyle = '#0c0e12';
      ctx.font = '700 9px system-ui, sans-serif';
      ctx.fillText(label, right2 ? x - 10.5 : x + 4, H - 8.5);
    };
    marker(xa, 'S', false);
    marker(xb, 'E', true);
    // ruler (seconds of the source)
    ctx.fillStyle = '#0f1116';
    ctx.fillRect(0, 0, W, RULER_H);
    ctx.fillStyle = 'rgba(255,255,255,0.08)';
    ctx.fillRect(0, RULER_H - 1, W, 1);
    const secPx = rate / this.fpp;
    const steps = [0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1, 2, 5, 10, 30, 60, 120, 300];
    const step = steps.find((s) => s * secPx >= 64) || 600;
    ctx.font = '10px system-ui, sans-serif';
    for (let t = Math.max(0, Math.floor(this.f0 / rate / step) * step); t * rate <= this.frameAt(W); t += step) {
      const x = this.x(t * rate);
      if (x < 0) continue;
      ctx.fillStyle = 'rgba(255,255,255,0.25)';
      ctx.fillRect(Math.round(x), RULER_H - 6, 1, 6);
      ctx.fillStyle = '#7d8596';
      ctx.fillText(step >= 1 ? `${Math.round(t)} s` : `${(t * 1000).toFixed(0)} ms`, x + 4, 8);
    }
  }

  /** What plays, as text: "0 ms → 1.250 s (1.250 s)" ("" when there is nothing). */
  info() {
    if (!this.src || !this.edit) return '';
    const [a, b] = editRange(this.src, this.edit);
    const rate = this.src.sampleRate;
    return `${formatTime(a / rate)} → ${formatTime(b / rate)}  (${formatTime((b - a) / rate)})`;
  }
}
