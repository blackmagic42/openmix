// VST3 HOST WORKER — the only place where Node.js runs in the page.
//
// The window enables Node in Web Workers (nodeIntegrationInWorker) so this
// worker can load the native host (native/vsthost). The page talks to it
// with messages; the audio itself goes through SharedArrayBuffers shared
// with the AudioWorklet (see vst-worklet.js), never through here.
//
// Every native call returns within its own time-out (see vsthost.cpp), so a
// plugin that hangs never blocks this worker for good. A plugin whose own
// window waits for the user (licence, activation…) is waited for instead:
// meanwhile the native host calls `onWait` about once a second, and this
// worker tells the page ({ id, wait: { dialog, running } }), so its own
// time-out starts again.

/* eslint-disable no-undef */
let host = null;
const rings = new Map(); // slot → Int32Array over its shared ring (kept alive)

// Only OpenMix's own native host, from a local path (never a network path)
function checkModulePath(p) {
  if (typeof p !== 'string' || !/[\\/]openmix_vsthost\.node$/i.test(p) || /^[\\/]{2}/.test(p)) {
    throw new Error('unexpected VST host module path');
  }
}

// Modification time of a plugin (its DLL inside a bundle): a plugin that
// crashed a scan is retried once its file changes (update, reinstall)
function pluginMtime(p) {
  const fs = require('fs');
  const path = require('path');
  try {
    const inner = path.join(p, 'Contents', 'x86_64-win', path.basename(p));
    return Math.round(fs.statSync(fs.existsSync(inner) ? inner : p).mtimeMs);
  } catch {
    return 0;
  }
}

function scanOne(a, onWait) {
  const mtime = pluginMtime(a.path);
  if (a.skipMtime != null && (a.skipMtime === 'any' || a.skipMtime === mtime)) {
    return { path: a.path, mtime, skipped: true, plugins: [] };
  }
  // (a native host built before scanOne existed: one module per scan call)
  const r = typeof host.scanOne === 'function' ? host.scanOne(a.path, a.timeout, onWait) : { plugins: host.scan([a.path]) };
  return { ...r, path: a.path, mtime };
}

// OpenMix's window handle (a decimal string), for the native host
function ownerHandle(o) {
  try { return o ? BigInt(o) : undefined; } catch { return undefined; }
}

// (the native host ignores the extra onWait argument before apiVersion 3)
function run(cmd, a, onWait) {
  switch (cmd) {
    case 'init':
      checkModulePath(a.modulePath);
      host = require(a.modulePath);
      host.init({ sampleRate: a.sampleRate, blockSize: a.blockSize, owner: ownerHandle(a.owner) });
      return { apiVersion: host.apiVersion || 1 };
    case 'scan':
      return host.scan(a.paths);
    case 'scanOne':
      return scanOne(a, onWait);
    case 'attach': {
      const view = new Int32Array(a.sab);
      rings.set(a.slot, view);
      host.attach(a.slot, view);
      return true;
    }
    case 'load': {
      const r = host.load(a.slot, a.path, a.uid || '', onWait);
      if (r.ok && a.state) {
        try {
          if (!host.setState(a.slot, Buffer.from(a.state, 'base64'), onWait)) r.stateError = 'settings not accepted';
        } catch (err) {
          // the plugin crashed or hung while its settings were restored
          // (loaded: it is in the slot all the same, the page unloads it)
          return { ok: false, loaded: true, error: String((err && err.message) || err), code: (err && err.code) || 'crashed' };
        }
      }
      return r;
    }
    case 'unload':
      host.unload(a.slot, onWait);
      return true;
    case 'openEditor':
      return host.openEditor(a.slot, ownerHandle(a.owner), onWait);
    case 'closeEditor':
      host.closeEditor(a.slot, onWait);
      return true;
    case 'getState': {
      const b = host.getState(a.slot, onWait);
      return b && b.length ? b.toString('base64') : null;
    }
    case 'status':
      return host.status(a.slot);
    case 'statuses':
      return a.slots.map((s) => host.status(s));
    case 'shutdown':
      if (host) host.shutdown();
      return true;
    default:
      throw new Error(`unknown command ${cmd}`);
  }
}

self.onmessage = (e) => {
  const { id, cmd, args } = e.data;
  // still running: dialog = a plugin window waits for the user; running =
  // this call's own plugin code runs (the window is most likely its plugin's)
  const onWait = (w) => self.postMessage({ id, wait: { dialog: !!(w && w.dialog), running: !!(w && w.running) } });
  try {
    if (!host && cmd !== 'init') throw new Error('VST host not started');
    self.postMessage({ id, ok: true, res: run(cmd, args || {}, onWait) });
  } catch (err) {
    self.postMessage({ id, ok: false, error: String((err && err.message) || err), code: (err && err.code) || undefined });
  }
};
