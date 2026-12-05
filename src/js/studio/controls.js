// OpenMix Studio: its own controls, so that nothing in the Studio is a default
// HTML widget. ICONS is one small set of line icons (16 px grid, the same
// stroke everywhere); knob(), numberDrag(), iconButton() and segmented() build
// the controls. They are plain DOM: no framework, no canvas.
//
// A knob is dragged up / down (Shift = fine), turned with the wheel, reset by
// a double click, and moved with the arrow keys when it has the focus.

const SVG_NS = 'http://www.w3.org/2000/svg';

// 16 x 16 line icons (stroke = currentColor). Each value is the content of the <svg>.
export const ICONS = {
  play: '<path d="M4.5 2.8v10.4L13 8z" fill="currentColor" stroke="none"/>',
  stop: '<rect x="3.5" y="3.5" width="9" height="9" rx="1" fill="currentColor" stroke="none"/>',
  loop: '<path d="M4 6V5a2 2 0 0 1 2-2h6l-2-2M12 10v1a2 2 0 0 1-2 2H4l2 2"/>',
  pencil: '<path d="M2.5 13.5l.8-3.2L10.6 3a1.4 1.4 0 0 1 2 0l.4.4a1.4 1.4 0 0 1 0 2L5.7 12.7z"/><path d="M9.5 4.2l2.3 2.3"/>',
  brush: '<path d="M13.5 2.5c-3 1.6-5.5 4-7 6.3l1.7 1.7c2.3-1.5 4.7-4 6.3-7z"/><path d="M6 9.5c-2 0-3 1.2-3 2.6 0 .8-.6 1.3-1 1.4 2 .6 4.6-.2 5-2.6"/>',
  eraser: '<path d="M6 13.5h7.5"/><path d="M3 10.2l6.3-6.9a1.3 1.3 0 0 1 1.9 0l2.1 2.2a1.3 1.3 0 0 1 0 1.8L8.4 12.6a1.5 1.5 0 0 1-2.1 0L3 9.9z" transform="translate(0 .3)"/>',
  scissors: '<circle cx="4" cy="4.5" r="1.8"/><circle cx="4" cy="11.5" r="1.8"/><path d="M5.5 5.6L13.5 12M5.5 10.4L13.5 4"/>',
  select: '<rect x="2.5" y="2.5" width="11" height="11" rx="1" stroke-dasharray="2.2 1.8"/>',
  mute: '<path d="M2.5 6.2h2.3L8 3.4v9.2L4.8 9.8H2.5z"/><path d="M10.5 6l3.5 4M14 6l-3.5 4"/>',
  magnet: '<path d="M3.5 2.5v5a4.5 4.5 0 0 0 9 0v-5h-3v5a1.5 1.5 0 0 1-3 0v-5z"/><path d="M3.5 5h3M9.5 5h3"/>',
  undo: '<path d="M5.5 3.5L2.5 6.5l3 3"/><path d="M2.5 6.5h7a4 4 0 0 1 0 8H7"/>',
  redo: '<path d="M10.5 3.5l3 3-3 3"/><path d="M13.5 6.5h-7a4 4 0 0 0 0 8H9"/>',
  plus: '<path d="M8 3v10M3 8h10"/>',
  copy: '<rect x="5.5" y="5.5" width="8" height="8" rx="1"/><path d="M10.5 5.5v-2a1 1 0 0 0-1-1h-6a1 1 0 0 0-1 1v6a1 1 0 0 0 1 1h2"/>',
  trash: '<path d="M2.5 4.5h11M6 4.5v-2h4v2M4 4.5l.6 9h6.8l.6-9M6.6 7v4M9.4 7v4"/>',
  close: '<path d="M3.5 3.5l9 9M12.5 3.5l-9 9"/>',
  keyboard: '<rect x="1.5" y="4" width="13" height="8" rx="1.2"/><path d="M4 6.5h.01M6.5 6.5h.01M9 6.5h.01M11.5 6.5h.01M4.5 9.5h7"/>',
  browser: '<rect x="2" y="2.5" width="12" height="11" rx="1.2"/><path d="M6 2.5v11"/>',
  rack: '<path d="M2.5 4h4M2.5 8h4M2.5 12h4"/><rect x="8.5" y="3" width="2" height="2" fill="currentColor" stroke="none"/><rect x="11.5" y="7" width="2" height="2" fill="currentColor" stroke="none"/><rect x="8.5" y="11" width="2" height="2" fill="currentColor" stroke="none"/>',
  piano: '<rect x="2" y="3" width="12" height="10" rx="1"/><path d="M6 3v10M10 3v10"/><path d="M5 3v5M11 3v5" stroke-width="2.4"/>',
  timeline: '<path d="M2 3.5h12M2 12.5h12"/><rect x="3" y="5.5" width="5" height="2.2" rx=".5" fill="currentColor" stroke="none"/><rect x="7" y="8.6" width="6" height="2.2" rx=".5" fill="currentColor" stroke="none"/>',
  chevronDown: '<path d="M4 6l4 4 4-4"/>',
  chevronUp: '<path d="M4 10l4-4 4 4"/>',
  wave: '<path d="M1.5 8h1.5l1.5-4 2 8 2-10 2 8 1.5-3.5h2.5"/>',
  drum: '<ellipse cx="8" cy="5" rx="5.5" ry="2.3"/><path d="M2.5 5v5.5c0 1.3 2.5 2.3 5.5 2.3s5.5-1 5.5-2.3V5"/>',
  save: '<path d="M3 2.5h8.5L13.5 4.5v9h-11v-11z"/><path d="M5 2.5v3.5h5.5V2.5M5 13.5v-4h6v4"/>',
  song: '<path d="M6 12V3.5l7-1.5V10"/><circle cx="4.2" cy="12" r="1.8"/><circle cx="11.2" cy="10" r="1.8"/>',
  pattern: '<rect x="2.5" y="2.5" width="4.5" height="4.5" rx=".6"/><rect x="9" y="2.5" width="4.5" height="4.5" rx=".6"/><rect x="2.5" y="9" width="4.5" height="4.5" rx=".6"/><rect x="9" y="9" width="4.5" height="4.5" rx=".6"/>'
};

export function icon(name, size = 16) {
  const svg = document.createElementNS(SVG_NS, 'svg');
  svg.setAttribute('viewBox', '0 0 16 16');
  svg.setAttribute('width', String(size));
  svg.setAttribute('height', String(size));
  svg.setAttribute('fill', 'none');
  svg.setAttribute('stroke', 'currentColor');
  svg.setAttribute('stroke-width', '1.5');
  svg.setAttribute('stroke-linecap', 'round');
  svg.setAttribute('stroke-linejoin', 'round');
  svg.setAttribute('aria-hidden', 'true');
  svg.classList.add('sx-icon');
  svg.innerHTML = ICONS[name] || '';
  return svg;
}

/** A button that is an icon (title = its name for the pointer and for screen readers). */
export function iconButton(name, title, onClick, cls = '') {
  const b = document.createElement('button');
  b.type = 'button';
  b.className = `sx-btn sx-icon-btn ${cls}`.trim();
  b.title = title;
  b.setAttribute('aria-label', title);
  b.appendChild(icon(name));
  if (onClick) b.addEventListener('click', onClick);
  return b;
}

/** Changes a button's icon. */
export function setIcon(button, name) {
  const old = button.querySelector('.sx-icon');
  const fresh = icon(name);
  if (old) old.replaceWith(fresh); else button.prepend(fresh);
}

/**
 * A row of exclusive choices. items: [{ value, icon?, label?, title }]. Returns
 * { el, set(value), get value }.
 */
export function segmented(items, value, onChange) {
  const wrap = document.createElement('div');
  wrap.className = 'sx-seg';
  wrap.setAttribute('role', 'radiogroup');
  let current = value;
  const buttons = new Map();
  const paint = () => buttons.forEach((b, v) => {
    b.classList.toggle('on', v === current);
    b.setAttribute('aria-checked', v === current ? 'true' : 'false');
  });
  for (const it of items) {
    const b = document.createElement('button');
    b.type = 'button';
    b.className = 'sx-btn';
    b.title = it.title || it.label || '';
    b.setAttribute('role', 'radio');
    b.setAttribute('aria-label', it.title || it.label || '');
    if (it.icon) b.appendChild(icon(it.icon));
    if (it.label) b.appendChild(document.createTextNode(it.label));
    b.addEventListener('click', () => {
      if (current === it.value) return;
      current = it.value;
      paint();
      if (onChange) onChange(current);
    });
    buttons.set(it.value, b);
    wrap.appendChild(b);
  }
  paint();
  return { el: wrap, set(v) { current = v; paint(); }, get value() { return current; } };
}

const clamp = (v, lo, hi) => Math.min(hi, Math.max(lo, v));

/**
 * A rotary knob. opts: { min, max, value, def (double click), log, step, label,
 * size (px), bipolar (arc from the centre), format(value) -> text,
 * onInput(value) while it moves, onChange(value) when released }.
 * Returns { el, set(value), get value }.
 */
export function knob(opts) {
  const { min, max, log = false, step = 0, size = 30, bipolar = false } = opts;
  let value = clamp(Number.isFinite(opts.value) ? opts.value : min, min, max);
  const toPos = (v) => (log ? Math.log(v / min) / Math.log(max / min) : (v - min) / (max - min));
  const toVal = (p) => {
    let v = log ? min * Math.pow(max / min, p) : min + (max - min) * p;
    if (step) v = Math.round(v / step) * step;
    return clamp(v, min, max);
  };
  const format = opts.format || ((v) => (Math.abs(v) >= 100 ? v.toFixed(0) : Math.abs(v) >= 10 ? v.toFixed(1) : v.toFixed(2)));

  const el = document.createElement('div');
  el.className = 'sx-knob';
  el.tabIndex = 0;
  el.setAttribute('role', 'slider');
  el.setAttribute('aria-valuemin', String(min));
  el.setAttribute('aria-valuemax', String(max));
  if (opts.label) el.setAttribute('aria-label', opts.label);
  const svg = document.createElementNS(SVG_NS, 'svg');
  svg.setAttribute('viewBox', '0 0 32 32');
  svg.setAttribute('width', String(size));
  svg.setAttribute('height', String(size));
  // a 270 degree arc, open at the bottom: r = 13, from 135 to 405 degrees
  const R = 13;
  const point = (p) => {
    const a = (135 + 270 * p) * Math.PI / 180;
    return [16 + R * Math.cos(a), 16 + R * Math.sin(a)];
  };
  const arc = (p0, p1) => {
    const [x0, y0] = point(p0);
    const [x1, y1] = point(p1);
    return `M${x0.toFixed(2)} ${y0.toFixed(2)}A${R} ${R} 0 ${Math.abs(p1 - p0) * 270 > 180 ? 1 : 0} ${p1 >= p0 ? 1 : 0} ${x1.toFixed(2)} ${y1.toFixed(2)}`;
  };
  const track = document.createElementNS(SVG_NS, 'path');
  track.setAttribute('class', 'sx-knob-track');
  track.setAttribute('d', arc(0, 1));
  const fill = document.createElementNS(SVG_NS, 'path');
  fill.setAttribute('class', 'sx-knob-fill');
  const cap = document.createElementNS(SVG_NS, 'circle');
  cap.setAttribute('class', 'sx-knob-cap');
  cap.setAttribute('cx', '16');
  cap.setAttribute('cy', '16');
  cap.setAttribute('r', '8.5');
  const tick = document.createElementNS(SVG_NS, 'path');
  tick.setAttribute('class', 'sx-knob-tick');
  svg.append(track, fill, cap, tick);
  el.appendChild(svg);
  let text = null;
  if (opts.label) {
    text = document.createElement('span');
    text.className = 'sx-knob-label';
    text.textContent = opts.label;
    el.appendChild(text);
  }

  const paint = () => {
    const p = toPos(value);
    const from = bipolar ? 0.5 : 0;
    fill.setAttribute('d', Math.abs(p - from) < 0.004 ? '' : arc(Math.min(from, p), Math.max(from, p)));
    const a = (135 + 270 * p) * Math.PI / 180;
    tick.setAttribute('d', `M${(16 + 3.5 * Math.cos(a)).toFixed(2)} ${(16 + 3.5 * Math.sin(a)).toFixed(2)}L${(16 + 8 * Math.cos(a)).toFixed(2)} ${(16 + 8 * Math.sin(a)).toFixed(2)}`);
    el.setAttribute('aria-valuenow', String(value));
    el.title = `${opts.label ? `${opts.label} : ` : ''}${format(value)}`;
  };
  const input = (v, final) => {
    const nv = clamp(v, min, max);
    const moved = nv !== value;
    value = nv;
    paint();
    if (moved && opts.onInput) opts.onInput(value);
    if (final && opts.onChange) opts.onChange(value);
  };

  let drag = null;
  el.addEventListener('pointerdown', (e) => {
    if (e.button !== 0) return;
    el.setPointerCapture(e.pointerId);
    drag = { y: e.clientY, p: toPos(value), moved: false };
    el.classList.add('drag');
    e.preventDefault();
    el.focus();
  });
  el.addEventListener('pointermove', (e) => {
    if (!drag) return;
    const dy = drag.y - e.clientY;
    if (Math.abs(dy) > 1) drag.moved = true;
    input(toVal(clamp(drag.p + dy / (e.shiftKey ? 900 : 180), 0, 1)), false);
  });
  const end = (e) => {
    if (!drag) return;
    const moved = drag.moved;
    drag = null;
    el.classList.remove('drag');
    try { el.releasePointerCapture(e.pointerId); } catch { /* not captured */ }
    if (moved && opts.onChange) opts.onChange(value);
  };
  el.addEventListener('pointerup', end);
  el.addEventListener('pointercancel', end);
  el.addEventListener('dblclick', () => { if (opts.def != null) input(opts.def, true); });
  el.addEventListener('wheel', (e) => {
    e.preventDefault();
    input(toVal(clamp(toPos(value) + (e.deltaY < 0 ? 1 : -1) * (e.shiftKey ? 0.005 : 0.03), 0, 1)), true);
  }, { passive: false });
  el.addEventListener('keydown', (e) => {
    const d = e.key === 'ArrowUp' || e.key === 'ArrowRight' ? 1 : e.key === 'ArrowDown' || e.key === 'ArrowLeft' ? -1 : 0;
    if (!d) return;
    e.preventDefault();
    e.stopPropagation();
    input(toVal(clamp(toPos(value) + d * (e.shiftKey ? 0.005 : 0.03), 0, 1)), true);
  });
  paint();
  return { el, set(v) { value = clamp(v, min, max); paint(); }, get value() { return value; } };
}

/**
 * A number changed by dragging up / down, by the wheel, or typed after a
 * double click. opts: { min, max, value, step, digits, title, onInput, onChange }.
 */
export function numberDrag(opts) {
  const { min, max, step = 1, digits = 0 } = opts;
  let value = clamp(opts.value, min, max);
  const el = document.createElement('div');
  el.className = 'sx-num';
  el.tabIndex = 0;
  if (opts.title) el.title = opts.title;
  const paint = () => { el.textContent = value.toFixed(digits); };
  const input = (v, final) => {
    const nv = clamp(Math.round(v / step) * step, min, max);
    const moved = nv !== value;
    value = nv;
    paint();
    if (moved && opts.onInput) opts.onInput(value);
    if (final && opts.onChange) opts.onChange(value);
  };
  let drag = null;
  el.addEventListener('pointerdown', (e) => {
    if (e.button !== 0 || el.querySelector('input')) return;
    el.setPointerCapture(e.pointerId);
    drag = { y: e.clientY, v: value, moved: false };
  });
  el.addEventListener('pointermove', (e) => {
    if (!drag) return;
    const dy = drag.y - e.clientY;
    if (Math.abs(dy) > 2) drag.moved = true;
    if (drag.moved) input(drag.v + Math.round(dy / (e.shiftKey ? 12 : 3)) * step, false);
  });
  const end = (e) => {
    if (!drag) return;
    const moved = drag.moved;
    drag = null;
    try { el.releasePointerCapture(e.pointerId); } catch { /* not captured */ }
    if (moved && opts.onChange) opts.onChange(value);
  };
  el.addEventListener('pointerup', end);
  el.addEventListener('pointercancel', end);
  el.addEventListener('wheel', (e) => {
    e.preventDefault();
    input(value + (e.deltaY < 0 ? 1 : -1) * step * (e.shiftKey ? 1 : 2), true);
  }, { passive: false });
  el.addEventListener('dblclick', () => {
    const field = document.createElement('input');
    field.type = 'text';
    field.value = value.toFixed(digits);
    el.textContent = '';
    el.appendChild(field);
    field.focus();
    field.select();
    const done = (keep) => {
      const v = Number(field.value.replace(',', '.'));
      field.remove();
      if (keep && Number.isFinite(v)) input(v, true); else paint();
    };
    field.addEventListener('blur', () => done(true));
    field.addEventListener('keydown', (e) => {
      e.stopPropagation();
      if (e.key === 'Enter') field.blur();
      if (e.key === 'Escape') { field.value = String(value); field.blur(); }
    });
  });
  paint();
  return { el, set(v) { value = clamp(v, min, max); if (!el.querySelector('input')) paint(); }, get value() { return value; } };
}
