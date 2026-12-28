const electron = require('electron');
const { app, BrowserWindow, dialog, session, Menu, shell, safeStorage } = electron;
const path = require('path');
const fsp = require('fs').promises;
const { fileURLToPath } = require('url');

// The app is often launched without a living console (shortcut, terminal
// closed after npm start): writes to stdout/stderr then hit a broken pipe
// (EPIPE) and each one popped Electron's "JavaScript error in the main
// process" box. Logs are a debug aid, never worth crashing the main
// process over, so stream errors are swallowed here once and for all.
if (process.stdout) process.stdout.on('error', () => {});
if (process.stderr) process.stderr.on('error', () => {});

const AUDIO_EXT = new Set(['.mp3', '.wav', '.flac', '.aif', '.aiff', '.aifc', '.ogg', '.m4a', '.aac', '.opus', '.webm']);

let win = null;

// DATA stays in the historical "Turbo Mix" folder whatever the display
// name (the OpenMix rename must NEVER lose the library, the analyses,
// the cues or the SoundCloud session)
app.setPath('userData', path.join(app.getPath('appData'), 'Turbo Mix'));

// "Delete all my OpenMix data" (⚙, see data-wipe-all): the data folder is
// emptied HERE, at the launch that follows, before anything reads it and
// before Chromium opens its own files in it (cookies, Local Storage,
// caches). Only OpenMix's copy of yt-dlp stays (a program, not data).
// Something still locked: done again at the next launch.
wipeDataFolderAtLaunch();

// OpenMix native engine (native/engine/SPEC.md §6.5): all its wiring lives in engine-main.js
const engineMain = require('./engine-main');

// --- OpenMix's own page ---
// The only page that gets window.api: src/index.html in the main window.
// Compared as a file path, case-insensitively (Chromium upper-cases the
// drive letter). Query and hash are ignored: the language-switch reload
// stays the same page. loadFile() leaves a '%' of the folder names as it is,
// and so does Chromium when no two hex digits follow (C:\100% Music →
// file:///C:/100%%20Music/…): escaped first, or decoding the path throws.
const APP_PAGE = path.join(__dirname, 'src', 'index.html').toLowerCase();
function isAppPage(url) {
  try {
    const u = new URL(String(url || '').replace(/%(?![0-9a-f]{2})/gi, '%25'));
    return u.protocol === 'file:' && fileURLToPath(u).toLowerCase() === APP_PAGE;
  } catch {
    return false;
  }
}
const isMainWindow = (wc) => !!(wc && win && !win.isDestroyed() && wc.id === win.webContents.id);

// IPC: every channel answers the app page of the main window and nothing
// else (another page, a frame inside it). main.js registers ALL its
// channels through this wrapper (handle and on), never through
// electron.ipcMain directly.
function fromAppPage(e) {
  const f = e && e.senderFrame;
  return !!(f && !f.parent && isMainWindow(e.sender) && isAppPage(f.url));
}
const ipcMain = {
  // invoke(): any other caller gets null
  handle(channel, fn) {
    electron.ipcMain.handle(channel, (e, ...args) => (fromAppPage(e) ? fn(e, ...args) : null));
  },
  // send(): any other message is dropped without a word (throwing here
  // would show Electron's error box over the decks). A sendSync caller
  // (channels named *-sync) still gets an answer, so it never hangs.
  on(channel, fn) {
    electron.ipcMain.on(channel, (e, ...args) => {
      if (fromAppPage(e)) fn(e, ...args);
      else if (channel.endsWith('-sync')) e.returnValue = null;
    });
  }
};

// The native engine's channels go through the same wrapper (its handlers
// only answer the app page too). Install AFTER the wrapper exists.
engineMain.install({ getWindow: () => win, app, ipcMain });

// DevTools (F12, Ctrl+Shift+I): in development (npm start) only. An
// installed OpenMix opens them only when started with --devtools or with
// OPENMIX_DEVTOOLS=1, to look into a bug.
const devtoolsAllowed = !app.isPackaged || process.env.OPENMIX_DEVTOOLS === '1' || process.argv.includes('--devtools');

// --- VST3 mode (⚙ VST3 plugins, off by default) ---
// Plugins run inside OpenMix: a Web Worker with Node loads the native host
// (src/js/vst-worker.js), and the audio goes through SharedArrayBuffers,
// which Chromium only enables for cross-origin-isolated pages or with the
// switch below (for every window of the app, sign-in windows included).
// So only users who turn VST3 on give up the window's Chromium sandbox
// and get that switch; everyone else keeps both. Read once, here: both
// only apply at launch.
function vstEnabledAtLaunch() {
  if (process.platform !== 'win32') return false; // the native host is Windows-only
  // (the settings' backup when the file itself is damaged, see readJsonSafe)
  const s = readJsonFileSync(settingsPath()) || readJsonFileSync(`${settingsPath()}.bak`);
  return !!s && s.vstEnabled === true;
}
const vstMode = vstEnabledAtLaunch();
if (vstMode) app.commandLine.appendSwitch('enable-features', 'SharedArrayBuffer');

// --- Permissions ---
// The main window gets only what OpenMix uses, for its own page: Web MIDI
// with SysEx (the Pioneer keep-alive that unlocks the controllers' LEDs),
// the clipboard (copy the guest link, paste a copied link) and the names
// of the audio devices (output and headphone pickers, setSinkId: the
// 'media' check). The microphone is never opened: no 'media' request is
// granted. Everything else (camera, location, notifications…) is refused.
const APP_REQUESTS = new Set(['midi', 'midiSysex', 'clipboard-read', 'clipboard-sanitized-write']);
const APP_CHECKS = new Set([...APP_REQUESTS, 'media']);
function setupPermissions() {
  const ses = session.defaultSession;
  ses.setPermissionRequestHandler((wc, permission, cb, details) => {
    const ok = APP_REQUESTS.has(permission) && isMainWindow(wc)
      && isAppPage((details && details.requestingUrl) || wc.getURL());
    if (!ok && !app.isPackaged) console.log(`[permissions] refused: ${permission}`);
    cb(ok);
  });
  ses.setPermissionCheckHandler((wc, permission, _origin, details) => {
    if (!APP_CHECKS.has(permission) || !isMainWindow(wc)) return false;
    if (permission === 'media' && details && details.mediaType === 'video') return false;
    return isAppPage((details && details.requestingUrl) || wc.getURL());
  });
}
app.whenReady().then(setupPermissions);

// Sign-in windows (Google, SoundCloud) and their pop-ups: no permission at
// all. Without a handler, Electron would grant them everything.
function denyAllPermissions(ses) {
  ses.setPermissionRequestHandler((_wc, _permission, cb) => cb(false));
  ses.setPermissionCheckHandler(() => false);
}

// No <webview> in any window (the tag is off anyway)
app.on('web-contents-created', (_e, wc) => {
  wc.on('will-attach-webview', (ev) => ev.preventDefault());
});

// Opens an http(s) link in the default browser, and nothing else (no
// local file, no protocol that would start another program)
function openWebLink(raw) {
  let u;
  try {
    u = new URL(String(raw || ''));
  } catch {
    return false;
  }
  if ((u.protocol !== 'https:' && u.protocol !== 'http:') || u.href.length > 2048) return false;
  shell.openExternal(u.href).catch(() => {});
  return true;
}

function createWindow() {
  win = new BrowserWindow({
    width: 1720,
    height: 990,
    minWidth: 1180,
    minHeight: 720,
    backgroundColor: '#0b0d12',
    title: 'OpenMix',
    // Title bar BUILT INTO the design (no more white Windows bar):
    // the window is frameless, the ⊟ ⊡ ✕ buttons float in a dark
    // overlay and the app's topbar serves as the drag area
    titleBarStyle: 'hidden',
    titleBarOverlay: { color: '#0b0d12', symbolColor: '#8a94ae', height: 40 },
    webPreferences: {
      preload: path.join(__dirname, 'preload.js'),
      contextIsolation: true,
      nodeIntegration: false,
      // Chromium's sandbox, except in VST3 mode: there the VST3 host worker
      // needs Node in Web Workers. The page itself never has Node, and its
      // CSP (default-src 'self') only allows the app's own worker scripts.
      sandbox: !vstMode,
      nodeIntegrationInWorker: vstMode,
      webviewTag: false,
      backgroundThrottling: false
    }
  });
  win.setMenuBarVisibility(false);

  // Renderer console piped to stdout: essential for diagnosing UI JS
  // errors from the terminal (2 signatures depending on the Electron
  // version)
  win.webContents.on('console-message', (e, ...args) => {
    const msg = typeof args[1] === 'string' ? args[1]
      : (e && typeof e.message === 'string' ? e.message : String(args[0] ?? ''));
    const lvl = typeof args[0] === 'number' ? args[0] : (e && e.level) || 0;
    if (lvl >= 2 || /error|Erreur|TypeError|ReferenceError/i.test(msg) || msg.startsWith('[midi]')) {
      console.log(`[renderer] ${msg}`);
    }
  });

  // Locks the page zoom: it is what made the UI "grow" little by little
  // (Ctrl+wheel / pinch, remembered between sessions).
  win.webContents.setZoomFactor(1.0);
  win.webContents.setVisualZoomLevelLimits(1, 1);
  win.webContents.on('zoom-changed', () => win.webContents.setZoomFactor(1.0));
  win.webContents.on('did-finish-load', () => win.webContents.setZoomFactor(1.0));
  win.webContents.on('before-input-event', (e, input) => {
    if (input.type !== 'keyDown') return;
    const key = String(input.key || '').toLowerCase();
    const ctrl = input.control || input.meta;
    // DevTools (see devtoolsAllowed). The installed app swallows these keys,
    // and Ctrl+R (reload) too. F5 stays a pad key: it never reloads.
    if (key === 'f12' || (ctrl && input.shift && key === 'i')) {
      if (devtoolsAllowed) win.webContents.toggleDevTools();
      else e.preventDefault();
      return;
    }
    if (ctrl && key === 'r' && !devtoolsAllowed) {
      e.preventDefault();
      return;
    }
    if (input.control && ['+', '-', '=', '0'].includes(input.key)) {
      e.preventDefault();
      win.webContents.setZoomFactor(1.0);
    }
  });

  // The window only ever shows the app page: no link, form, redirect or
  // injected markup can load another page into it (that page would get
  // window.api). Reloading the app page (language switch) is allowed.
  const stayOnAppPage = (e, url) => {
    if (!isAppPage(e.url || url)) e.preventDefault();
  };
  win.webContents.on('will-navigate', stayOnAppPage);
  win.webContents.on('will-redirect', stayOnAppPage);
  // No pop-up windows: an http(s) link meant for a new window opens in the
  // browser instead
  win.webContents.setWindowOpenHandler(({ url }) => {
    openWebLink(url);
    return { action: 'deny' };
  });

  win.loadFile(path.join(__dirname, 'src', 'index.html'));
}

app.whenReady().then(async () => {
  Menu.setApplicationMenu(null); // also removes the default menu's zoom shortcuts
  await loadSettings();
  // What older versions left for YouTube (cookies in clear, the old Google
  // session folder) and plain-text copies a crash left in the temp folder:
  // encrypted or deleted in the background. yt-dlp runs and the ⚙ account
  // line wait for it (ytReady).
  ytReady = ytMigrateLegacy();
  // One-time cleanup (see purgeLegacySession), before the page asks for the
  // SoundCloud accounts. The window never waits more than 5 s for it.
  await Promise.race([purgeLegacySession(), new Promise((resolve) => setTimeout(resolve, 5000))]);
  scCacheTask(scCacheForgetNames); // once: the usernames older versions wrote in the cache
  // The caches' rules (see scCacheMaintain, stemsPrune), in the background:
  // the SoundCloud copies first (track loads wait for it, 10 s at most)
  scCacheTask(async () => {
    await scStemsMigrate();
    await scCacheMaintain({ startup: true });
  });
  setTimeout(() => stemsTask(() => stemsPrune()).catch(() => {}), 20000);
  createWindow();
});
app.on('window-all-closed', () => app.quit());

// --- Sign-ins at rest (SoundCloud tokens, the YouTube cookie jar) ---
// Encrypted with Electron's safeStorage: DPAPI on Windows (readable by this
// Windows account only), the Keychain on macOS. That protects a copy of the
// data folder taken off this PC or read from another Windows account, not
// malware running as the user. Where it is unavailable (Linux without a
// keyring), sign-ins are kept in memory for this session only: never
// written in clear.
let secretsWarned = false;
function secretsAvailable() {
  let ok = false;
  try {
    ok = safeStorage.isEncryptionAvailable()
      && !(process.platform === 'linux' && safeStorage.getSelectedStorageBackend?.() === 'basic_text');
  } catch {
    ok = false;
  }
  if (!ok && !secretsWarned) {
    secretsWarned = true;
    console.warn('[secrets] system encryption unavailable: sign-ins are kept for this session only');
  }
  return ok;
}
// → base64 text, or null (unavailable: the caller keeps it in memory only)
function sealSecret(text) {
  if (!secretsAvailable()) return null;
  try {
    return safeStorage.encryptString(String(text)).toString('base64');
  } catch (err) {
    console.warn('[secrets] encryption failed:', err && err.message);
    return null;
  }
}
// Throws when it can't be decrypted here (another PC or Windows account)
const openSecret = (b64) => safeStorage.decryptString(Buffer.from(String(b64), 'base64'));

// --- The library and settings files: written so that they can't be lost ---
// turbo-mix-cache.json (analyses, grids, cues, playlists, history) and
// turbo-settings.json. A write goes to a temporary file next to the real
// one (a unique name: another OpenMix may be running), flushed to the disk,
// then renamed over the real file: the disk always holds a whole version,
// the old one or the new one, never half of one (power cut, crash, full
// disk, quitting mid-write). One write at a time per file; a write asked
// for while another one runs waits for it, and only the newest data is then
// written. The synchronous write of the shutdown (cache-save-sync) never
// collides with a write in progress: that one sees it is older and drops
// its copy. Next to each file, a backup (.bak): the library's is the file
// as it was loaded at launch (known good: it was just read), the settings'
// is rewritten with every save (it never keeps a removed account's sign-in
// longer than the file does).
let wiping = false; // "Delete all my OpenMix data" under way: nothing is written any more
const jsonStores = new Map(); // file → its write state
function jsonStore(file) {
  let st = jsonStores.get(file);
  if (!st) {
    // gen: number of the newest data asked for; written: of the newest on
    // disk; inflight: the write running; unsaved: data whose write failed
    // (tried again when OpenMix quits); readOnly: the file couldn't be read
    // at launch, so nothing is written over it during this session
    st = { file, gen: 0, written: 0, seq: 0, pending: null, inflight: null, running: null, unsaved: null, readOnly: false };
    jsonStores.set(file, st);
  }
  return st;
}
const JSON_RENAME_RETRY = new Set(['EPERM', 'EACCES', 'EBUSY']); // Defender, the indexer: a moment
const jsonTmpName = (st) => `${st.file}.${process.pid}.${++st.seq}.tmp`;
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));
function sleepSync(ms) {
  Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms);
}

// Saves `json` (a string) as `file` → true once it, or newer data, is on
// disk; false if it couldn't be written. Never rejects.
function writeJsonAtomic(file, json) {
  const st = jsonStore(file);
  if (st.readOnly) return Promise.resolve(false);
  const gen = ++st.gen;
  return new Promise((resolve) => {
    if (st.pending) {
      st.pending.json = json;
      st.pending.gen = gen;
      st.pending.waiters.push(resolve);
    } else {
      st.pending = { json, gen, waiters: [resolve] };
    }
    if (!st.running) st.running = jsonDrain(st);
  });
}
async function jsonDrain(st) {
  try {
    while (st.pending) {
      const job = st.pending;
      st.pending = null;
      st.inflight = job;
      let ok = false;
      try {
        ok = await jsonWriteJob(st, job);
      } catch (err) {
        console.warn(`[data] ${path.basename(st.file)} not saved:`, err && (err.code || err.message));
      }
      st.inflight = null;
      if (ok) {
        if (st.unsaved && st.unsaved.gen <= st.written) st.unsaved = null;
      } else if (job.gen > st.written) {
        st.unsaved = { json: job.json, gen: job.gen };
      }
      for (const w of job.waiters) w(ok);
    }
  } finally {
    st.running = null;
  }
}
async function jsonWriteJob(st, job) {
  if (job.gen <= st.written) return true; // newer data already landed (the shutdown write)
  const tmp = jsonTmpName(st);
  try {
    await fsp.mkdir(path.dirname(st.file), { recursive: true });
    const fh = await fsp.open(tmp, 'w');
    try {
      await fh.writeFile(job.json, 'utf8');
      await fh.sync();
    } finally {
      await fh.close();
    }
    for (let i = 0; ; i++) {
      if (job.gen <= st.written) return true;
      try {
        // (synchronous: no other write can land between the check and the swap)
        require('fs').renameSync(tmp, st.file);
        st.written = job.gen;
        return true;
      } catch (err) {
        if (!JSON_RENAME_RETRY.has(err.code) || i >= 9) throw err;
        await sleep(50 + 25 * i);
      }
    }
  } finally {
    await fsp.rm(tmp, { force: true }).catch(() => {});
  }
}
// Synchronous version (OpenMix closing): the same temporary file and rename.
// When the rename stays refused, written in place as a last resort: at that
// point it's that or losing the data.
function writeJsonAtomicSync(file, json) {
  const st = jsonStore(file);
  if (st.readOnly) return false;
  const fs = require('fs');
  const gen = ++st.gen;
  const tmp = jsonTmpName(st);
  try {
    fs.mkdirSync(path.dirname(file), { recursive: true });
    const fd = fs.openSync(tmp, 'w');
    try {
      fs.writeFileSync(fd, json, 'utf8');
      fs.fsyncSync(fd);
    } finally {
      fs.closeSync(fd);
    }
    for (let i = 0; ; i++) {
      try {
        fs.renameSync(tmp, file);
        break;
      } catch (err) {
        if (JSON_RENAME_RETRY.has(err.code) && i < 9) {
          sleepSync(50);
          continue;
        }
        fs.writeFileSync(file, json, 'utf8');
        break;
      }
    }
    st.written = Math.max(st.written, gen);
    if (st.unsaved && st.unsaved.gen <= st.written) st.unsaved = null;
    return true;
  } catch (err) {
    console.warn(`[data] ${path.basename(file)} not saved:`, err && (err.code || err.message));
    return false;
  } finally {
    try { fs.rmSync(tmp, { force: true }); } catch { /* already gone */ }
  }
}
// Every write asked for so far has ended (written or failed)
async function jsonStoresIdle() {
  for (;;) {
    const busy = [...jsonStores.values()].map((st) => st.running).filter(Boolean);
    if (!busy.length) return;
    await Promise.all(busy); // (a backup chained on one of them is queued by then)
  }
}
// OpenMix quitting: the newest data of each file not on disk yet (a write
// cut short, or one that failed) gets one synchronous try
function jsonFlushNow() {
  for (const st of jsonStores.values()) {
    const last = [st.pending, st.inflight, st.unsaved].filter((j) => j && j.gen > st.written)
      .sort((a, b) => b.gen - a.gen)[0];
    if (last) writeJsonAtomicSync(st.file, last.json);
  }
}

// A JSON object, or null (not JSON, or not an object)
function parseJsonObject(text) {
  try {
    const v = JSON.parse(text);
    return v && typeof v === 'object' && !Array.isArray(v) ? v : null;
  } catch {
    return null;
  }
}
// (a function declaration: vstEnabledAtLaunch, at the top, uses it)
function readJsonFileSync(file) {
  try {
    return parseJsonObject(require('fs').readFileSync(file, 'utf8'));
  } catch {
    return null;
  }
}
// → { text } or { code } (ENOENT: no such file). Other errors (a scanner or
// the indexer holding it) are tried again for about 2 s.
async function readTextRetry(file) {
  for (let i = 0; ; i++) {
    try {
      return { text: await fsp.readFile(file, 'utf8') };
    } catch (err) {
      const code = (err && err.code) || 'EIO';
      if (code === 'ENOENT' || i >= 4) return { code };
      await sleep(200 * (i + 1));
    }
  }
}
// A damaged file is renamed <name>.corrupt-<date>.json, never written over;
// the 3 newest are kept. → its new path, or null if it couldn't be moved.
async function jsonSetAside(file) {
  const dir = path.dirname(file);
  const base = path.basename(file, '.json');
  const stamp = new Date().toISOString().replace(/[-:]/g, '').replace('T', '-').replace(/\..*$/, '');
  const target = path.join(dir, `${base}.corrupt-${stamp}.json`);
  for (let i = 0; ; i++) {
    try {
      await fsp.rename(file, target);
      break;
    } catch (err) {
      if (!JSON_RENAME_RETRY.has(err && err.code) || i >= 9) return null;
      await sleep(100);
    }
  }
  console.warn(`[data] ${path.basename(file)} was damaged: kept as ${path.basename(target)}`);
  try {
    const old = (await fsp.readdir(dir)).filter((n) => n.startsWith(`${base}.corrupt-`) && n.endsWith('.json'))
      .sort().reverse().slice(3);
    for (const n of old) await fsp.rm(path.join(dir, n), { force: true }).catch(() => {});
  } catch { /* nothing to tidy */ }
  return target;
}
// Temporary files left by a write that was cut short (an OpenMix still
// running keeps its own, unless they are a day old)
async function jsonSweepTemp(file) {
  const dir = path.dirname(file);
  const base = `${path.basename(file)}.`;
  let names = [];
  try {
    names = await fsp.readdir(dir);
  } catch {
    return;
  }
  for (const n of names) {
    if (!n.startsWith(base) || !n.endsWith('.tmp')) continue;
    const m = /\.(\d+)\.\d+\.tmp$/.exec(n);
    const pid = m ? Number(m[1]) : 0;
    const p = path.join(dir, n);
    if (pid === process.pid) continue;
    if (pid && processAlive(pid)) {
      const st = await fsp.stat(p).catch(() => null);
      if (!st || Date.now() - st.mtimeMs < 86400e3) continue;
    }
    await fsp.rm(p, { force: true }).catch(() => {});
  }
}
// Reads one of those files → { data, status, text?, aside?, backupAt? }:
//  - 'ok': the file as it is (text: its content);
//  - 'missing': no file yet (first launch): an empty object;
//  - 'restored': the file was damaged or gone, its backup is used (aside:
//    where the damaged file was put, backupAt: the backup's date);
//  - 'corrupt': damaged with no usable backup: kept aside too, and OpenMix
//    starts from an empty object;
//  - 'unreadable': there, but it can't be read now (another program holds
//    it): the backup is used if there is one, and nothing is written over
//    that file during this session — it never gets replaced by less.
async function readJsonSafe(file) {
  await jsonSweepTemp(file);
  const main = await readTextRetry(file);
  const data = main.text !== undefined ? parseJsonObject(main.text) : null;
  if (data) return { data, status: 'ok', text: main.text };
  const bakFile = `${file}.bak`;
  const bak = await readTextRetry(bakFile);
  const bakData = bak.text !== undefined ? parseJsonObject(bak.text) : null;
  const backupAt = bakData ? await fsp.stat(bakFile).then((s) => s.mtimeMs, () => null) : null;
  if (main.code === 'ENOENT') {
    if (!bakData) return { data: {}, status: 'missing' };
    console.warn(`[data] ${path.basename(file)} is missing: its backup is used`);
    return { data: bakData, status: 'restored', backupAt };
  }
  const aside = main.code ? null : await jsonSetAside(file);
  if (!aside) {
    jsonStore(file).readOnly = true;
    console.warn(`[data] ${path.basename(file)} can't be read now (${main.code || 'locked'}): it won't be written this session`);
    return { data: bakData || {}, status: 'unreadable', backupAt };
  }
  return bakData ? { data: bakData, status: 'restored', aside, backupAt } : { data: {}, status: 'corrupt', aside };
}

// --- Persistent main-side settings (SoundCloud accounts, client_id…) ---
// (a function declaration: vstEnabledAtLaunch, at the top, reads it too)
function settingsPath() {
  return path.join(app.getPath('userData'), 'turbo-settings.json');
}
let settings = {};
// Nothing is written before the file has been read: a request served in
// the meantime (a guest's search reaches the LAN server, which starts on
// its own) would otherwise replace every setting with the empty startup state
let settingsLoaded = false;
async function loadSettings() {
  const r = await readJsonSafe(settingsPath());
  settings = r.data;
  const converted = scLoadAccounts(); // never throws
  settingsLoaded = true;
  // Taken from the backup: written back at once. Otherwise the backup is
  // brought up to date if a crash left it behind the file.
  if (converted || r.status === 'restored' || r.status === 'corrupt') {
    await saveSettings();
  } else if (r.status === 'ok') {
    const bak = await fsp.readFile(`${settingsPath()}.bak`, 'utf8').catch(() => null);
    if (bak !== r.text) writeJsonAtomic(`${settingsPath()}.bak`, r.text);
  }
}
// → true once saved (the file, then its backup with the same content).
// Unawaited calls are fine: writes never overlap (see writeJsonAtomic).
function saveSettings() {
  if (!settingsLoaded || wiping) return Promise.resolve(false);
  let json;
  try {
    json = JSON.stringify(settingsForDisk());
  } catch {
    return Promise.resolve(false);
  }
  return writeJsonAtomic(settingsPath(), json)
    .then((ok) => ok && writeJsonAtomic(`${settingsPath()}.bak`, json));
}
// What goes to disk: a copy of the settings where each SoundCloud token is
// encrypted (tokenEnc), never in clear. The account objects in memory are
// left as they are (requests in flight hold them).
function settingsForDisk() {
  const out = { ...settings };
  delete out.scToken; // older versions' plain-text copy of the first token
  if (Array.isArray(settings.scAccounts)) {
    out.scAccounts = settings.scAccounts.map((a) => {
      const o = { id: a.id, name: a.name ?? null };
      if (a.owner) o.owner = true;
      if (a.fromCookie) o.fromCookie = true;
      const enc = a.token ? sealSecret(a.token) : scSealed.get(a);
      if (enc) o.tokenEnc = enc;
      return o;
    });
  }
  return out;
}

// Connected SoundCloud accounts (b2b: mine + my buddy's), each with ITS
// OWN token. Saved as { id, name, owner?, fromCookie?, tokenEnc }; in
// memory the same objects carry `token` in clear (every request reads it),
// which is never written.
//  - id: random and stable. Saved references (playlists, history, the
//    deck session) name their account by it, never by its position.
//  - owner: the DJ's own account — the first one connected on this PC, or
//    the one marked "This is my account" (sc-set-owner) — the only one ever
//    used in place of another (see scAcctFor).
// Loading converts what older versions saved (tokens in clear, the scToken
// copy of the first one, the single-account scToken setting): the save
// that follows writes them encrypted. An account whose token can't be
// decrypted here stays listed, without its token ("⚠ Reconnect").
const scSealed = new WeakMap(); // account → its tokenEnc, while encryption is unavailable (kept as it is)
const newAccountId = () => require('crypto').randomUUID();
function scLoadAccounts() {
  let dirty = false;
  // The guard tests the PRESENCE of the array (even empty), never scToken:
  // a deleted account must never come back
  if (!Array.isArray(settings.scAccounts)) {
    const legacy = typeof settings.scToken === 'string' && settings.scToken ? settings.scToken : null;
    settings.scAccounts = legacy ? [{ name: null, token: legacy, fromCookie: true }] : [];
    // The historical token came from the default session's cookie: the
    // migration counts as adoption, that cookie will never be read again
    if (legacy) settings.scCookieMigrated = true;
    dirty = !!legacy;
  }
  if ('scToken' in settings) {
    delete settings.scToken;
    dirty = true;
  }
  // First launch with ids: the first account becomes the owner, and the
  // positions older references used are frozen (see scAcctByRef)
  const first = !Array.isArray(settings.scLegacyIds);
  settings.scAccounts = settings.scAccounts.filter((a) => a && typeof a === 'object').map((a, i) => {
    const acct = {
      id: typeof a.id === 'string' && a.id ? a.id : newAccountId(),
      name: typeof a.name === 'string' ? a.name : null,
      token: null
    };
    if (a.owner === true || (first && i === 0)) acct.owner = true;
    if (a.fromCookie) acct.fromCookie = true;
    if (acct.id !== a.id || acct.owner !== a.owner) dirty = true;
    if (typeof a.token === 'string' && a.token) {
      acct.token = a.token; // in clear (older version): encrypted by the next save
      dirty = true;
    } else if (typeof a.tokenEnc === 'string' && a.tokenEnc) {
      if (!secretsAvailable()) {
        scSealed.set(acct, a.tokenEnc); // maybe readable at the next launch: kept
      } else {
        try {
          acct.token = openSecret(a.tokenEnc);
        } catch {
          console.warn('[soundcloud] a saved sign-in can\'t be decrypted on this PC: reconnect that account');
          dirty = true; // never readable here: dropped
        }
      }
    }
    return acct;
  });
  if (first) {
    settings.scLegacyIds = settings.scAccounts.map((a) => a.id);
    dirty = true;
  }
  return dirty;
}
function scAccounts() {
  if (!Array.isArray(settings.scAccounts)) settings.scAccounts = []; // (replaced by loadSettings)
  return settings.scAccounts;
}
// A new account (sign-in): the owner when it's the first one on this PC.
// Once the owner's account is removed, none is: the page then asks at the
// next sign-in whether that account is the DJ's own; and whenever another
// account is added, whether it is the DJ's own instead (sc-login,
// sc-set-owner) — a friend who signed in first never stays the owner
// unnoticed.
function scNewAccount(name, token, extra = {}) {
  const accounts = scAccounts();
  const acct = { id: newAccountId(), name, token, ...extra };
  if (!accounts.length) acct.owner = true;
  accounts.push(acct);
  return acct;
}
// What the page gets: never a token
const scAccountList = () => scAccounts().map((a) => ({ id: a.id, name: a.name, expired: !a.token, owner: !!a.owner }));

// The account the page names: its id (saved references), its position in
// the list (the views on screen, rebuilt whenever the list changes), or
// 'legacy:<n>' for a reference saved before accounts had ids — mapped
// through the order they had at the first launch with ids, which no
// removal shifts. null: unknown (removed since) or none named.
function scAcctByRef(ref) {
  const accounts = scAccounts();
  if (typeof ref === 'string' && ref) {
    const m = /^legacy:(\d{1,3})$/.exec(ref);
    const id = m ? (Array.isArray(settings.scLegacyIds) ? settings.scLegacyIds[Number(m[1])] : null) : ref;
    return (id && accounts.find((a) => a.id === id)) || null;
  }
  if (Number.isInteger(ref) && ref >= 0) return accounts[ref] || null;
  return null;
}
// Account to use for a request: the one named, while it has a token —
// never another one in its place (a friend's account is never used for
// someone else's requests: expired, it's an anonymous request, and the page
// offers to reconnect it). Nothing named, or an account removed since: the
// PC owner's account, if signed in. null = anonymous (public client_id).
function scAcctFor(ref) {
  const named = scAcctByRef(ref);
  if (named) return named.token ? named : null;
  const owner = scAccounts().find((a) => a.owner);
  return owner && owner.token ? owner : null;
}

ipcMain.handle('pick-folder', async () => {
  const r = await dialog.showOpenDialog(win, {
    title: 'Choose your music folder',
    properties: ['openDirectory']
  });
  if (r.canceled || !r.filePaths.length) return null;
  return r.filePaths[0];
});

// Rekordbox import: pick the collection's XML export (the only .xml file
// read-file then accepts)
let pickedXml = null;
ipcMain.handle('pick-xml', async () => {
  const r = await dialog.showOpenDialog(win, {
    title: 'Choose the Rekordbox XML export',
    properties: ['openFile'],
    filters: [{ name: 'Rekordbox XML', extensions: ['xml'] }]
  });
  pickedXml = r.canceled || !r.filePaths.length ? null : path.resolve(r.filePaths[0]);
  return pickedXml;
});

// SAMPLER: pick one or more audio files to put on the pads
ipcMain.handle('pick-samples', async () => {
  const r = await dialog.showOpenDialog(win, {
    title: 'Choose samples',
    properties: ['openFile', 'multiSelections'],
    filters: [{ name: 'Audio', extensions: ['mp3', 'wav', 'ogg', 'flac', 'm4a', 'aac', 'aif', 'aiff', 'opus', 'webm'] }]
  });
  return r.canceled ? [] : r.filePaths;
});

// st.truncated: folders were left out (too deep, or the cap was reached) —
// the page says so instead of showing part of the folder as if it were all
const SCAN_MAX_FILES = 4000;
const SCAN_MAX_DEPTH = 6;
async function walk(dir, out, depth = 0, st = {}) {
  // cap: a drive root must not drown the app
  if (depth > SCAN_MAX_DEPTH || out.length > SCAN_MAX_FILES) {
    st.truncated = true;
    return;
  }
  // At a drive ROOT we do NOT recurse (hours of scanning): folder
  // navigation lets the user go and find the music
  if (depth === 0 && /^[A-Za-z]:[\\/]?$/.test(dir)) {
    let entries0;
    try {
      entries0 = await fsp.readdir(dir, { withFileTypes: true });
    } catch {
      return;
    }
    for (const e of entries0) {
      if (!e.isDirectory() && AUDIO_EXT.has(path.extname(e.name).toLowerCase())) {
        const p = path.join(dir, e.name);
        try {
          const st = await fsp.stat(p);
          out.push({ path: p, name: path.parse(e.name).name, size: st.size, mtime: st.mtimeMs });
        } catch { /* unreadable */ }
      }
    }
    return;
  }
  let entries;
  try {
    entries = await fsp.readdir(dir, { withFileTypes: true });
  } catch {
    return;
  }
  for (const e of entries) {
    const p = path.join(dir, e.name);
    if (e.isDirectory()) {
      await walk(p, out, depth + 1, st);
    } else if (AUDIO_EXT.has(path.extname(e.name).toLowerCase())) {
      try {
        const st = await fsp.stat(p);
        out.push({
          path: p,
          name: path.parse(e.name).name,
          size: st.size,
          mtime: st.mtimeMs
        });
      } catch { /* unreadable file: skip it */ }
    }
  }
}

// → { files, truncated, max } (truncated: see walk)
ipcMain.handle('scan-folder', async (_e, dir) => {
  const out = [];
  const st = { truncated: false };
  await walk(dir, out, 0, st);
  out.sort((a, b) => a.name.localeCompare(b.name, 'fr', { sensitivity: 'base' }));
  return { files: out, truncated: st.truncated, max: SCAN_MAX_FILES };
});

// --- What the page may read from disk (read-file, read-cover) ---
// Audio, wherever the user keeps music, plus the video containers yt-dlp
// falls back to on sites without an audio-only stream (TikTok, X…) and
// that Rekordbox collections can point to. Never the settings, the cookies
// or anything else in the data folder: there, only the audio caches listed
// below may be read (a new audio cache in the data folder goes in the list).
const READABLE_EXT = new Set([...AUDIO_EXT, '.mp4', '.m4v', '.mov', '.mkv', '.mka']);
const READABLE_DATA_DIRS = ['sc-cache', 'stems'];

// p is dir itself or inside it (path.relative ignores case on Windows)
function isInside(dir, p) {
  const rel = path.relative(dir, p);
  return rel === '' || (rel !== '..' && !rel.startsWith(`..${path.sep}`) && !path.isAbsolute(rel));
}
// Resolved path of a file the page may read, or null. Network shares
// (\\NAS\music) are fine; \\.\ and \\?\ device paths are not.
function readablePath(p) {
  if (typeof p !== 'string' || !p || p.length > 4096 || !path.isAbsolute(p)) return null;
  if (/^[\\/]{2}[.?][\\/]/.test(p)) return null;
  const file = path.resolve(p);
  const ext = path.extname(file).toLowerCase();
  if (ext === '.xml') return pickedXml && pickedXml.toLowerCase() === file.toLowerCase() ? file : null;
  if (!READABLE_EXT.has(ext)) return null;
  const data = app.getPath('userData');
  if (isInside(data, file) && !insideDlRoot(file)
    && !READABLE_DATA_DIRS.some((d) => isInside(path.join(data, d), file))) return null;
  return file;
}

ipcMain.handle('read-file', async (_e, p) => {
  const file = readablePath(p);
  if (!file) return null; // missing path, or a file the page has no business reading
  return fsp.readFile(file);
});

// Remote artwork: https only, from SoundCloud's or YouTube's image servers
// (the hosts the page's CSP allows, checked again after redirects), images
// only, 5 MB and 15 s at most
const COVER_MAX = 5 * 1024 * 1024;
const coverHostOk = (u) => u.protocol === 'https:'
  && (u.hostname === 'sndcdn.com' || u.hostname.endsWith('.sndcdn.com') || u.hostname === 'i.ytimg.com');
async function fetchCover(src) {
  let u;
  try {
    u = new URL(src);
  } catch {
    return null;
  }
  if (!coverHostOk(u)) return null;
  const r = await fetch(u.href, { signal: AbortSignal.timeout(15000) });
  const type = String(r.headers.get('content-type') || '').split(';')[0].trim().toLowerCase();
  if (!r.ok || !coverHostOk(new URL(r.url)) || !/^image\/[a-z0-9.+-]+$/.test(type)
    || Number(r.headers.get('content-length')) > COVER_MAX) {
    if (r.body) r.body.cancel().catch(() => {});
    return null;
  }
  const chunks = [];
  let size = 0;
  for await (const chunk of r.body) {
    size += chunk.length;
    if (size > COVER_MAX) return null; // leaving the loop cancels the download
    chunks.push(chunk);
  }
  return { data: Buffer.concat(chunks).toString('base64'), format: type };
}

// Track COVER ART: tags of the local file (ID3/FLAC/MP4 via
// music-metadata) or download of a remote artwork (SoundCloud).
// Returns { data: base64, format: mime } or null.
ipcMain.handle('read-cover', async (_e, src) => {
  try {
    if (/^https?:/i.test(String(src || ''))) return await fetchCover(String(src));
    const file = readablePath(src);
    if (!file) return null;
    const mm = await import('music-metadata'); // ESM package: dynamic import
    const meta = await mm.parseFile(file, { duration: false });
    const pic = meta.common.picture && meta.common.picture[0];
    if (!pic) return null;
    return { data: Buffer.from(pic.data).toString('base64'), format: pic.format || 'image/jpeg' };
  } catch {
    return null;
  }
});

const cachePath = () => path.join(app.getPath('userData'), 'turbo-mix-cache.json');
// What ⚙ Privacy & data shows about the library (counted at load and at every save)
let cacheStats = { entries: 0, history: 0 };
function noteCacheStats(obj) {
  if (!obj || typeof obj !== 'object') return;
  let entries = 0;
  for (const k in obj) if (!k.startsWith('__')) entries++;
  cacheStats = { entries, history: Array.isArray(obj.__history) ? obj.__history.length : 0 };
}

// The library, plus what happened when it couldn't be read as it is
// (__loadError: { status, aside, backupAt }, see readJsonSafe): the page
// tells the DJ, and never saves that field back
let cacheBackedUp = false;
ipcMain.handle('cache-load', async () => {
  const r = await readJsonSafe(cachePath());
  const data = r.data;
  delete data.__loadError;
  noteCacheStats(data);
  // The file just read is known good: it becomes the backup, once per launch
  if (r.status === 'ok' && !cacheBackedUp) {
    cacheBackedUp = true;
    writeJsonAtomic(`${cachePath()}.bak`, r.text);
  }
  if (r.status !== 'ok' && r.status !== 'missing') {
    data.__loadError = { status: r.status, aside: r.aside ? path.basename(r.aside) : null, backupAt: r.backupAt || null };
  }
  return data;
});

// Saved through writeJsonAtomic: one write at a time, never half a file.
// opts.backup: the backup gets the same content (the history was cleared:
// the old entries mustn't stay in it). app-restart waits for the writes,
// and no new one starts once it runs: app.exit would cut it mid-write.
let restarting = false; // set by app-restart
ipcMain.handle('cache-save', (_e, obj, opts) => {
  // null: not now — OpenMix restarts (the page saved the library just
  // before) or its data is being deleted; false: the write failed
  if (restarting || wiping) return null;
  if (jsonStore(cachePath()).readOnly) return false;
  let json;
  try {
    json = JSON.stringify(obj);
  } catch {
    return false;
  }
  noteCacheStats(obj);
  const done = writeJsonAtomic(cachePath(), json);
  if (!opts || opts.backup !== true) return done;
  return done.then((ok) => ok && writeJsonAtomic(`${cachePath()}.bak`, json));
});

// SYNCHRONOUS version for app shutdown: blocks until written to disk —
// quitting can no longer cut off a beatgrid save mid-flight. A cache-save
// write still running is older: it drops its copy.
ipcMain.on('cache-save-sync', (e, obj, opts) => {
  if (wiping) {
    e.returnValue = false;
    return;
  }
  try {
    const json = JSON.stringify(obj);
    noteCacheStats(obj);
    let ok = writeJsonAtomicSync(cachePath(), json);
    if (ok && opts && opts.backup === true) ok = writeJsonAtomicSync(`${cachePath()}.bak`, json);
    e.returnValue = ok;
  } catch {
    e.returnValue = false;
  }
});

// Quitting while a write still runs (a save of the last second, a settings
// change): OpenMix waits for it, 5 s at most, then quits; what is still not
// on disk then gets a last synchronous try
let quitAfterWrites = false;
app.on('before-quit', (e) => {
  if (quitAfterWrites || ![...jsonStores.values()].some((st) => st.running)) return;
  e.preventDefault();
  quitAfterWrites = true;
  Promise.race([jsonStoresIdle(), sleep(5000)]).finally(() => app.quit());
});
app.on('will-quit', () => {
  if (!wiping) jsonFlushNow();
});

// --- Rekordbox grids: reading ANLZ files (format documented by reverse
// engineering, crate-digger project). PPTH = track path,
// PQTZ = full grid: each beat with its position (ms), its local tempo
// (BPM×100) and its number within the bar (1-2-3-4). All big-endian.
function parseAnlz(b) {
  if (b.length < 12 || b.toString('ascii', 0, 4) !== 'PMAI') return null;
  const headerLen = b.readUInt32BE(4);
  const fileLen = Math.min(b.readUInt32BE(8), b.length);
  let off = headerLen;
  const out = { path: null, beats: [], anchor: 0, bpm: null };
  const tempos = [];
  while (off + 12 <= fileLen) {
    const tag = b.toString('ascii', off, off + 4);
    const totalLen = b.readUInt32BE(off + 8);
    if (totalLen <= 12) break;
    if (tag === 'PPTH' && off + 16 <= fileLen) {
      const pathLen = b.readUInt32BE(off + 12);
      let s = '';
      for (let i = off + 16; i + 1 < Math.min(off + 16 + pathLen, fileLen); i += 2) {
        const code = (b[i] << 8) | b[i + 1];
        if (code === 0) break;
        s += String.fromCharCode(code);
      }
      out.path = s;
    } else if (tag === 'PQTZ' && off + 24 <= fileLen) {
      const count = b.readUInt32BE(off + 20);
      let firstOne = -1;
      for (let i = 0, p = off + 24; i < count && p + 8 <= off + totalLen; i++, p += 8) {
        const beatNum = b.readUInt16BE(p);
        tempos.push(b.readUInt16BE(p + 2));
        out.beats.push(b.readUInt32BE(p + 4) / 1000);
        if (firstOne < 0 && beatNum === 1) firstOne = i;
      }
      out.anchor = Math.max(0, firstOne);
    }
    off += totalLen;
  }
  if (tempos.length) {
    tempos.sort((a, b2) => a - b2);
    out.bpm = tempos[tempos.length >> 1] / 100;
  }
  return out;
}

ipcMain.handle('rb-grids', async () => {
  const roots = [
    path.join(app.getPath('appData'), 'Pioneer', 'rekordbox', 'share', 'PIONEER', 'USBANLZ'),
    path.join(app.getPath('appData'), 'Pioneer', 'rekordbox6', 'share', 'PIONEER', 'USBANLZ')
  ];
  const out = [];
  for (const root of roots) {
    let dirs;
    try { dirs = await fsp.readdir(root); } catch { continue; }
    for (const d of dirs) {
      let subs;
      try { subs = await fsp.readdir(path.join(root, d)); } catch { continue; }
      for (const u of subs) {
        try {
          const r = parseAnlz(await fsp.readFile(path.join(root, d, u, 'ANLZ0000.DAT')));
          // < 8 beats = sample or jingle, useless for a grid
          if (r && r.path && r.bpm && r.beats.length >= 8) {
            out.push({
              name: r.path.split('/').pop().toLowerCase(),
              beats: r.beats,
              anchor: r.anchor,
              bpm: r.bpm,
              lastBeat: r.beats[r.beats.length - 1]
            });
          }
        } catch { /* missing or unreadable file: skip */ }
      }
    }
  }
  return out;
});

// --- Phone remote: small HTTP server on the local network ---
// The phone console (/), the guest page (/guest) and the HTTP API start
// with the app and need no pairing: a phone or the Android app only needs
// the PC's address. The protections below stay invisible to them: Host
// and Origin checks (DNS rebinding, requests sent by other web sites),
// size and rate limits, guests' messages kept for the DJ only.
const REMOTE_PORT = 8722;
const CMD_BODY_MAX = 64 * 1024;  // /cmd: room for the raw MIDI diagnostics
const VOTE_BODY_MAX = 16 * 1024; // /vote: a real vote is well under 2 KB
let remoteServer = null;
let remoteListening = false;     // the port is bound
let remoteError = null;          // code of the last bind failure (EADDRINUSE…)
let remoteReady = null;          // settles to true / false once listen() is done
let remoteState = { decks: [], xf: 0.5 };

ipcMain.on('remote-state', (_e, s) => { remoteState = s; });

// Compact waveforms + library pushed by the renderer for the console
const remoteWaves = [null, null, null, null];
let remoteLibData = { stamp: 0, items: [] };
// Guests get a trimmed copy: playable tracks only (no folder, account or
// playlist rows, no view title), and never the DJ's play history
let remoteGuestLib = { stamp: 0, items: [] };
ipcMain.on('remote-wave', (_e, i, payload) => {
  if (i >= 0 && i < 4) remoteWaves[i] = payload;
});
ipcMain.on('remote-lib', (_e, d) => {
  remoteLibData = d;
  if (d && d.mode !== 'hist' && Array.isArray(d.items)) {
    remoteGuestLib = {
      stamp: d.stamp,
      items: d.items.filter((it) => it && !it.pl).map((it) => ({ name: it.name, bpm: it.bpm ?? null }))
    };
  }
});

// --- 📨 CROWD REQUESTS: guests vote for tracks / send messages from
// /guest. No account and no third-party service (only the ☁ SoundCloud
// tab asks SoundCloud, anonymously). Everything stays in memory and is
// erased by "Clear" or when OpenMix closes ---
const GUEST_MSG_MAX = 25;   // messages kept = messages the DJ panel shows
const GUEST_VOTE_MAX = 500; // distinct requested tracks
const guestVotes = new Map(); // track name -> { name, bpm, votes, url?, art? }
let guestMsgs = [];
// New id at launch and on "Clear": the guest page then forgets which
// tracks this phone already voted for
const newGuestParty = () => require('crypto').randomBytes(6).toString('hex');
let guestParty = newGuestParty();
function guestSnapshot() {
  return {
    votes: [...guestVotes.values()].sort((a, b) => b.votes - a.votes).slice(0, 60),
    msgs: guestMsgs.slice(-GUEST_MSG_MAX)
  };
}
ipcMain.handle('guest-get', () => guestSnapshot());

// QR CODE for the guest page: friends scan the DJ's screen and land
// straight on /guest — generated main-side (qrcode package), returned as a dataURL
ipcMain.handle('guest-qr', async (_e, url) => {
  try {
    const QRCode = require('qrcode');
    return await QRCode.toDataURL(url, {
      margin: 1,
      width: 220,
      color: { dark: '#0a0b0e', light: '#eef0f5' }
    });
  } catch {
    return null;
  }
});

// The DJ's panel gets the new snapshot at most 4 times a second, the last
// one always arrives: a burst of votes no longer re-renders it each time
let guestPushTimer = null;
let guestPushedAt = 0;
function guestPush() {
  if (guestPushTimer) return;
  guestPushTimer = setTimeout(() => {
    guestPushTimer = null;
    guestPushedAt = Date.now();
    try {
      if (win && !win.isDestroyed()) win.webContents.send('guest-req', guestSnapshot());
    } catch { /* window closed */ }
  }, Math.max(0, guestPushedAt + 250 - Date.now()));
}

// What a guest may send: plain text, a SoundCloud track link and its
// SoundCloud artwork. Nothing else reaches the DJ's window.
const SC_PAGE_RE = /^https:\/\/(www\.|m\.|on\.)?soundcloud\.com\/[^\s"'<>\\\u0000-\u001f\u007f]*$/i;
const SC_ART_RE = /^https:\/\/([a-z0-9-]+\.)*sndcdn\.com\/[^\s"'<>\\\u0000-\u001f\u007f]+$/i;
function guestLink(raw, re) {
  if (typeof raw !== 'string') return null;
  const s = raw.trim();
  return s.length <= 400 && re.test(s) ? s : null;
}
// A number (README API: {"name": "title", "bpm": 128}) — null otherwise
function guestBpm(raw) {
  if (typeof raw !== 'number' && (typeof raw !== 'string' || !raw.trim())) return null;
  const b = Number(raw);
  return Number.isFinite(b) && b > 0 && b < 1000 ? Math.round(b * 10) / 10 : null;
}

// Per-address token buckets, in memory only (never logged nor saved): the
// burst absorbs a guest's quick taps, only floods are refused. Idle
// addresses are forgotten once their bucket is full again (sweep below).
function makeLimiter(burst, refillMs) {
  const buckets = new Map(); // address -> { tokens, at }
  return {
    sweep(now) {
      for (const [k, b] of buckets) if (now - b.at > burst * refillMs) buckets.delete(k);
    },
    take(key) {
      const now = Date.now();
      let b = buckets.get(key);
      if (!b) {
        if (buckets.size >= 5000) buckets.delete(buckets.keys().next().value);
        b = { tokens: burst, at: now };
        buckets.set(key, b);
      } else {
        b.tokens = Math.min(burst, b.tokens + (now - b.at) / refillMs);
        b.at = now;
      }
      if (b.tokens < 1) return false;
      b.tokens -= 1;
      return true;
    }
  };
}
const voteLimiter = makeLimiter(10, 1000); // per phone: 10 at once, then 1 per second

// One counted vote per track and per phone every 10 minutes: replaying
// POST /vote no longer inflates a request. Memory only, emptied by "Clear".
const GUEST_REVOTE_MS = 10 * 60000;
const guestVoteSeen = new Map(); // "address\ntrack" -> time of the counted vote
function guestVoteIsNew(addr, key) {
  const now = Date.now();
  const k = `${addr}\n${key}`;
  const at = guestVoteSeen.get(k);
  if (at && now - at < GUEST_REVOTE_MS) return false;
  guestVoteSeen.delete(k); // re-added at the end: the Map stays in age order
  guestVoteSeen.set(k, now);
  for (const [old, t] of guestVoteSeen) {
    if (now - t < GUEST_REVOTE_MS && guestVoteSeen.size <= 5000) break;
    guestVoteSeen.delete(old);
  }
  return true;
}

// Full list: the least-voted request goes (the oldest among equals) —
// a flood of one-off names never pushes the popular requests out
function guestEvictOne() {
  let victim = null;
  for (const e of guestVotes.values()) {
    if (!victim || e.votes < victim.votes) victim = e;
    if (e.votes <= 1) break;
  }
  if (victim) guestVotes.delete(victim.name);
}

// Records a POST /vote body. Returns true when the DJ's panel must update.
function guestRecord(v, addr, local) {
  if (!v || typeof v !== 'object') return false;
  if (v.msg && String(v.msg).trim()) {
    guestMsgs.push({ msg: String(v.msg).trim().slice(0, 140), at: Date.now() });
    if (guestMsgs.length > GUEST_MSG_MAX) guestMsgs.splice(0, guestMsgs.length - GUEST_MSG_MAX);
    return true;
  }
  if (!v.name) return false;
  const key = String(v.name).trim().slice(0, 200);
  if (!key) return false;
  // Scripts on this PC (bots relaying many people) are not deduplicated
  if (!local && !guestVoteIsNew(addr, key)) return false;
  let cur = guestVotes.get(key);
  if (!cur) {
    if (guestVotes.size >= GUEST_VOTE_MAX) guestEvictOne();
    cur = { name: key, bpm: guestBpm(v.bpm), votes: 0 };
    guestVotes.set(key, cur);
  }
  cur.votes++;
  // Request coming from the SOUNDCLOUD SEARCH: keep the link and
  // the cover art — the DJ loads the track in one click even if
  // it isn't in their library. The first link wins: a later vote
  // never points a request at another track, and a cover only
  // comes with the link that was kept (a library vote followed by
  // a SoundCloud one still gains both).
  const url = guestLink(v.url, SC_PAGE_RE);
  if (url && !cur.url) cur.url = url;
  const art = url && url === cur.url ? guestLink(v.art, SC_ART_RE) : null;
  if (art && !cur.art) cur.art = art;
  return true;
}

// --- SoundCloud search for guests: anonymous (never the DJ's or a
// friend's account, only the public client_id like a logged-out visitor),
// cached 60 s, limited per phone and overall ---
const scGuestCache = new Map();   // lower-cased query -> { at, body }
const scGuestPending = new Map(); // lower-cased query -> promise of the body
const scGuestLimiter = makeLimiter(6, 2000);  // per phone: 6 at once, then 1 every 2 s
const scGuestGlobal = makeLimiter(20, 1500);  // all guests together: ~40 per minute
const SC_GUEST_INFLIGHT_MAX = 3;
let scGuestInflight = 0;
// Never the raw error to a guest: it can name an account
const SC_GUEST_DOWN = { ok: false, code: 'unavailable', error: 'SoundCloud search unavailable', tracks: [] };
const SC_GUEST_SLOW = { ok: false, code: 'rate', error: 'Too many searches, wait a few seconds', tracks: [] };
async function guestScSearch(raw, addr) {
  const q = String(raw || '').trim().slice(0, 100);
  if (q.length < 2) return { body: { ok: true, tracks: [] } };
  const key = q.toLowerCase();
  const now = Date.now();
  for (const [k, c] of scGuestCache) {
    if (now - c.at < 60000) break;
    scGuestCache.delete(k);
  }
  const hit = scGuestCache.get(key);
  if (hit) return { body: hit.body };
  // Same search already running (the page sends Enter + its own timer)
  if (scGuestPending.has(key)) return { body: await scGuestPending.get(key) };
  if (!scGuestLimiter.take(addr) || !scGuestGlobal.take('*') || scGuestInflight >= SC_GUEST_INFLIGHT_MAX) {
    return { status: 429, body: SC_GUEST_SLOW };
  }
  scGuestInflight++;
  const job = scSearchTracks(q, null, { anonymous: true }).then((r) => {
    if (!r.ok) return SC_GUEST_DOWN;
    // DRM-protected tracks are NOT offered to guests: they couldn't be
    // loaded, so there's no point letting them vote for them
    const tracks = r.tracks.filter((t) => !t.drm).slice(0, 40).map((t) => ({
      name: t.name,
      url: t.permalink,
      artist: t.artist,
      artistUrl: t.artistUrl,
      art: t.artwork || null,
      // In ms for the page. A SNIP track's duration is its 30 s preview
      dur: Math.round((t.fullDuration || t.duration || 0) * 1000)
    }));
    return { ok: true, tracks };
  }).finally(() => {
    scGuestInflight--;
    scGuestPending.delete(key);
  });
  scGuestPending.set(key, job);
  const body = await job;
  if (body.ok) {
    scGuestCache.set(key, { at: Date.now(), body });
    if (scGuestCache.size > 200) scGuestCache.delete(scGuestCache.keys().next().value);
  }
  return { body };
}

ipcMain.handle('guest-clear', () => {
  guestVotes.clear();
  guestMsgs = [];
  guestVoteSeen.clear();
  scGuestCache.clear();
  guestParty = newGuestParty();
  return guestSnapshot();
});

// Phones' addresses and guests' searches are forgotten on time, even when
// nobody sends anything more (what the guest page's notice promises)
setInterval(() => {
  const now = Date.now();
  voteLimiter.sweep(now);
  scGuestLimiter.sweep(now);
  scGuestGlobal.sweep(now);
  for (const [k, t] of guestVoteSeen) {
    if (now - t < GUEST_REVOTE_MS) break; // age order: the rest is recent
    guestVoteSeen.delete(k);
  }
  for (const [k, c] of scGuestCache) {
    if (now - c.at < 60000) break;
    scGuestCache.delete(k);
  }
}, 60000).unref();

// Address of the device on the other end, IPv4 form ("::ffff:" removed)
const remotePeer = (req) => String((req.socket && req.socket.remoteAddress) || '').replace(/^::ffff:/i, '');
const isLoopback = (addr) => addr === '::1' || /^127\./.test(addr);

// DNS REBINDING: a web page served under its own domain name and pointed
// at this PC sends that name in Host. Accepted: any IP address (what
// phones, the Android app, the guest QR code and local scripts use; a page
// loaded from a raw IP cannot be rebound), localhost and this PC's name.
function remoteHostOk(hostHeader, local) {
  if (!hostHeader) return local; // HTTP/1.0 scripts on this PC only
  const h = String(hostHeader).trim().toLowerCase();
  let name;
  if (h.startsWith('[')) {
    const end = h.indexOf(']');
    if (end < 0 || !/^(:\d+)?$/.test(h.slice(end + 1))) return false;
    name = h.slice(1, end);
  } else {
    const m = /^([^:]+)(:\d+)?$/.exec(h);
    if (!m) return false;
    name = m[1];
  }
  name = name.replace(/\.$/, '');
  if (require('net').isIP(name)) return true;
  const me = require('os').hostname().toLowerCase();
  return name === 'localhost' || name === me || name === `${me}.local`;
}

// CROSS-SITE REQUESTS: a browser stamps every POST (and every cross-site
// fetch) with the page's Origin. Our own pages call back their own
// address; curl and scripts send no Origin at all.
function remoteOriginOk(req) {
  const o = req.headers.origin;
  if (o === undefined) return true;
  return String(o).toLowerCase() === `http://${String(req.headers.host || '').toLowerCase()}`;
}

function remoteJson(res, status, obj, extra) {
  res.writeHead(status, {
    'Content-Type': 'application/json',
    'Cache-Control': 'no-store',
    'X-Content-Type-Options': 'nosniff',
    ...extra
  });
  res.end(JSON.stringify(obj));
}
function remoteDeny(res, status) {
  res.writeHead(status, { 'Content-Type': 'text/plain; charset=utf-8', Connection: 'close' });
  res.end();
}

// JSON request body, refused beyond `max` bytes (413): no device can make
// the main process buffer megabytes. onJson(undefined) = not JSON.
function readJsonBody(req, res, max, onJson) {
  const tooLarge = () => {
    remoteDeny(res, 413);
    req.destroy();
  };
  if (Number(req.headers['content-length']) > max) {
    tooLarge();
    return;
  }
  const chunks = [];
  let size = 0;
  let refused = false;
  req.on('data', (d) => {
    if (refused) return;
    size += d.length;
    if (size > max) {
      refused = true;
      chunks.length = 0;
      tooLarge();
      return;
    }
    chunks.push(d);
  });
  req.on('end', () => {
    if (refused) return;
    let v;
    try { v = JSON.parse(Buffer.concat(chunks).toString('utf8')); } catch { v = undefined; }
    try {
      onJson(v);
    } catch (err) {
      console.error('[remote] request failed:', err && err.message);
      if (!res.headersSent) res.writeHead(500);
      if (!res.writableEnded) res.end();
    }
  });
}

// The pages live in src/ and are re-read on every request (reloading the
// phone = latest version, no rebuild). A failure stays in this PC's
// console: a phone never sees a path or a stack.
function serveHtml(res, file) {
  let html;
  try {
    html = require('fs').readFileSync(path.join(__dirname, 'src', file), 'utf8');
  } catch (err) {
    console.error(`[remote] cannot read ${file}:`, err && err.code);
    res.writeHead(500, { 'Content-Type': 'text/plain; charset=utf-8' });
    res.end('OpenMix: page unavailable');
    return;
  }
  res.writeHead(200, {
    'Content-Type': 'text/html; charset=utf-8',
    'X-Content-Type-Options': 'nosniff',
    'X-Frame-Options': 'DENY',        // no other site can frame the console
    'Referrer-Policy': 'no-referrer'  // cover images don't learn the PC's address
  });
  res.end(html);
}

function remoteRoute(req, res) {
  const addr = remotePeer(req);
  const local = isLoopback(addr);
  if (!remoteHostOk(req.headers.host, local) || !remoteOriginOk(req)) {
    remoteDeny(res, 403);
    return;
  }
  // Path and query parsed by hand: URLSearchParams never throws on a
  // malformed escape (decodeURIComponent did, in the main process)
  const raw = String(req.url || '/');
  const qi = raw.indexOf('?');
  const route = qi < 0 ? raw : raw.slice(0, qi);
  const query = new URLSearchParams(qi < 0 ? '' : raw.slice(qi + 1));

  if (req.method === 'POST' && route === '/cmd') {
    readJsonBody(req, res, CMD_BODY_MAX, (c) => {
      // Only a command object goes to the window, never a bare value
      if (c && typeof c === 'object' && !Array.isArray(c) && win && !win.isDestroyed()) {
        win.webContents.send('remote-cmd', c);
      }
      res.writeHead(204);
      res.end();
    });
    return;
  }
  if (route === '/state') {
    remoteJson(res, 200, remoteState);
    return;
  }
  if (route === '/shot') {
    // Screenshot of the OpenMix window (documentation/README) — ONLY
    // from this PC: never exposed to the network
    if (!local || !win || win.isDestroyed()) {
      remoteDeny(res, 403);
      return;
    }
    win.webContents.capturePage().then((img) => {
      res.writeHead(200, { 'Content-Type': 'image/png' });
      res.end(img.toPNG());
    }).catch(() => {
      if (!res.headersSent) res.writeHead(500);
      if (!res.writableEnded) res.end();
    });
    return;
  }
  if (route === '/wave') {
    const m = /^\d$/.exec(query.get('d') || '');
    const w = m ? remoteWaves[Number(m[0])] : null;
    remoteJson(res, 200, w || { stamp: 0 });
    return;
  }
  if (route === '/lib') {
    remoteJson(res, 200, remoteLibData);
    return;
  }
  // --- GUEST pages and API (track votes, messages) ---
  if (route === '/guest/lib') {
    remoteJson(res, 200, remoteGuestLib);
    return;
  }
  // SOUNDCLOUD SEARCH FOR GUESTS: they search the WHOLE catalog from
  // their phone, not just your library
  if (route === '/scsearch') {
    guestScSearch(query.get('q'), addr)
      .catch(() => ({ body: SC_GUEST_DOWN }))
      .then((out) => {
        try { remoteJson(res, out.status || 200, out.body); } catch { /* connection gone */ }
      });
    return;
  }
  if (route === '/guest') {
    serveHtml(res, 'guest.html');
    return;
  }
  if (route === '/requests') {
    const s = guestSnapshot();
    // Messages are for the DJ: only this PC gets them. Guests' phones poll
    // this route for the vote counts and the party id.
    remoteJson(res, 200, local
      ? { ...s, party: guestParty }
      : { votes: s.votes, msgs: [], party: guestParty });
    return;
  }
  if (req.method === 'POST' && route === '/vote') {
    if (!local && !voteLimiter.take(addr)) {
      remoteJson(res, 429, { ok: false, code: 'rate' }, { 'Retry-After': '2' });
      return;
    }
    readJsonBody(req, res, VOTE_BODY_MAX, (v) => {
      if (guestRecord(v, addr, local)) guestPush();
      res.writeHead(204);
      res.end();
    });
    return;
  }
  // The phone console lives in src/remote.html
  serveHtml(res, 'remote.html');
}

// Nothing a phone sends may throw out of the request listener: the main
// process would show its error dialog over the DJ's screen
function remoteHandle(req, res) {
  try {
    remoteRoute(req, res);
  } catch (err) {
    console.error('[remote] request failed:', err && err.message);
    try {
      if (!res.headersSent) res.writeHead(500);
      if (!res.writableEnded) res.end();
    } catch { /* connection gone */ }
  }
}

// Addresses of this PC a phone could reach, best first. Virtual adapters
// (VPN, WSL/Hyper-V, VirtualBox…) are ranked down, never dropped: a DJ may
// really use Tailscale, and a Hyper-V external switch carries the real
// LAN. Names only lower a score (they are localized or renamed); the
// address used by the default route is the strongest hint.
const VIRTUAL_NIC_RE = /vEthernet|WSL|Hyper-V|Default Switch|VirtualBox|VMware|VMnet|Tailscale|ZeroTier|Hamachi|Radmin|NordLynx|WireGuard|OpenVPN|TAP-Windows|Wintun|Docker|Npcap|Bluetooth|^(utun|tun|tap|wg|zt|docker|br-|veth|virbr|vboxnet|vmnet|bridge)/i;
function nicScore(name, address, routeIp) {
  const [a, b] = address.split('.').map(Number);
  const privateNet = a === 10 || (a === 172 && b >= 16 && b <= 31) || (a === 192 && b === 168);
  const virtual = VIRTUAL_NIC_RE.test(name);
  let s = 0;
  if (privateNet) s += 20;
  if (a === 100 && b >= 64 && b <= 127) s -= 40; // carrier-grade NAT: Tailscale & co
  if (a === 169 && b === 254) s -= 100;           // link-local: nobody can reach it
  if (virtual) s -= 50;
  if (address === routeIp && privateNet && !virtual) s += 40;
  return s;
}
// Local address the default route would use. A UDP connect() sends NO
// packet: it only asks the system for its route. null when offline.
function defaultRouteIp() {
  return new Promise((resolve) => {
    let sock = null;
    let done = false;
    const finish = (ip) => {
      if (done) return;
      done = true;
      try { sock.close(); } catch { /* already closed */ }
      resolve(ip);
    };
    try {
      sock = require('dgram').createSocket('udp4');
      sock.on('error', () => finish(null));
      sock.connect(9, '192.0.2.1', (err) => {
        let ip = null;
        if (!err) {
          try { ip = sock.address().address; } catch { /* no route */ }
        }
        finish(ip);
      });
      setTimeout(() => finish(null), 500).unref();
    } catch {
      finish(null);
    }
  });
}
async function lanCandidates() {
  let nets = {};
  try { nets = require('os').networkInterfaces(); } catch { /* no network info */ }
  const routeIp = await defaultRouteIp();
  const list = [];
  for (const [name, addrs] of Object.entries(nets)) {
    for (const n of addrs || []) {
      if ((n.family === 'IPv4' || n.family === 4) && !n.internal) {
        list.push({ name, address: n.address, score: nicScore(name, n.address, routeIp) });
      }
    }
  }
  // Stable sort: equal scores keep the system order (interface metric on Windows)
  return list.sort((x, y) => y.score - x.score);
}
// What the app shows: the URL for phones (chosen network, otherwise the
// best one) and every candidate. IPC only, never served over HTTP.
async function remoteInfo() {
  const cands = await lanCandidates();
  const chosen = cands.find((c) => c.name === settings.remoteIface);
  const pick = chosen || cands[0];
  return {
    ok: remoteListening && !!remoteServer,
    error: remoteError,
    url: `http://${pick ? pick.address : 'localhost'}:${REMOTE_PORT}`,
    iface: chosen ? chosen.name : null, // null = automatic choice
    candidates: cands.map((c) => ({ name: c.name, address: c.address }))
  };
}

// Loopback IPv6 twin of the server (::1), same handler and same checks:
// "localhost" may resolve to ::1 first, and clients without happy eyeballs
// (Python requests, PowerShell…) would wait for that refused attempt on
// every new connection before trying 127.0.0.1. Never reachable from the
// network. Started once the IPv4 port is ours; any failure (IPv6 turned
// off: EADDRNOTAVAIL…) is ignored, those clients then use 127.0.0.1.
let remoteServer6 = null;
function startRemoteLoopback6() {
  if (remoteServer6) return;
  const server = require('http').createServer(remoteHandle);
  server.requestTimeout = 15000;
  server.headersTimeout = 15000;
  remoteServer6 = server;
  let up = false;
  let tries = 0;
  server.on('listening', () => { up = true; });
  server.on('error', (err) => {
    if (up) return;
    // The port can stay busy for a moment when OpenMix restarts itself
    if (err && err.code === 'EADDRINUSE' && ++tries < 3) {
      setTimeout(() => {
        server.close();
        server.listen(REMOTE_PORT, '::1');
      }, 1500);
      return;
    }
    remoteServer6 = null;
  });
  server.listen(REMOTE_PORT, '::1');
}

function startRemoteServer() {
  if (remoteServer) return remoteReady;
  const http = require('http');
  const server = http.createServer(remoteHandle);
  // A request must arrive within 15 s (party Wi-Fi retransmits): nobody
  // can hold connections open for minutes. Polling is not affected.
  server.requestTimeout = 15000;
  server.headersTimeout = 15000;
  remoteServer = server;
  remoteListening = false;
  remoteReady = new Promise((resolve) => {
    let tries = 0;
    server.on('listening', () => {
      remoteListening = true;
      remoteError = null;
      startRemoteLoopback6();
      resolve(true);
    });
    server.on('error', (err) => {
      const code = (err && err.code) || 'ERROR';
      if (remoteListening) {
        console.error('[remote] server error:', code);
        return;
      }
      // The port can stay busy for a moment when OpenMix restarts itself
      if (code === 'EADDRINUSE' && ++tries < 3) {
        setTimeout(() => {
          server.close();
          server.listen(REMOTE_PORT, '0.0.0.0');
        }, 1500);
        return;
      }
      // Port taken by another program, OpenMix opened twice…: the app
      // stays alive, the DJ is told (remote-start), Settings can retry
      console.error(`[remote] cannot listen on port ${REMOTE_PORT}:`, code);
      remoteError = code;
      remoteServer = null;
      resolve(false);
    });
  });
  // IPv4 only: phones and the Android app use the IPv4 address shown in
  // the app, and the console stays off the PC's public IPv6 addresses
  // (IPv6 only on ::1, see startRemoteLoopback6)
  server.listen(REMOTE_PORT, '0.0.0.0');
  return remoteReady;
}

// The phone console is ALWAYS ready: server started at launch
app.whenReady().then(() => startRemoteServer());

// Starts the server if needed (retries after a failed bind) and returns
// { ok, error, url, iface, candidates }
ipcMain.handle('remote-start', async () => {
  await startRemoteServer();
  return remoteInfo();
});
// Network the phone URL and the guest QR code point to, remembered by
// adapter NAME (its address changes with every Wi-Fi). null = automatic.
ipcMain.handle('remote-set-iface', async (_e, name) => {
  if (typeof name === 'string' && name) settings.remoteIface = name.slice(0, 200);
  else delete settings.remoteIface;
  await saveSettings();
  return remoteInfo();
});

// --- Stems: vocals/drums/bass/instrumental separation via Demucs (local AI) ---
// THE RIGHT PYTHON. Plain "python" takes the FIRST one on the PATH: it
// only took another program (a "hermes-agent" venv) slipping in first
// for the stems to vanish — its Python has no Demucs. So we look for
// A Python that can import demucs (py launcher, standard installs,
// conda…), then remember its path.
let demucsPy = null;      // path of the validated python
let demucsCuda = false;    // torch sees an NVIDIA GPU
let demucsPySearch = null; // search in progress (shared)

function pyTest(exe, args = []) {
  const { spawn } = require('child_process');
  return new Promise((resolve) => {
    let out = '';
    let done = false;
    const finish = (v) => { if (!done) { done = true; resolve(v); } };
    let p;
    try {
      p = spawn(exe, [...args, '-c',
        'import demucs, sys, torch; print(int(torch.cuda.is_available())); print(sys.executable)'],
        { windowsHide: true, env: { ...process.env, PYTHONIOENCODING: 'utf-8' } });
    } catch { finish(null); return; }
    // import torch can take several seconds on a cold start
    const t = setTimeout(() => { try { p.kill(); } catch { /* nothing */ } finish(null); }, 90000);
    p.stdout.on('data', (d) => { out += d; });
    p.on('error', () => { clearTimeout(t); finish(null); });
    p.on('close', (code) => {
      clearTimeout(t);
      const lines = out.trim().split(/\r?\n/);
      const exePath = lines.pop();
      if (code === 0 && exePath) demucsCuda = lines.pop() === '1';
      finish(code === 0 && exePath ? exePath : null);
    });
  });
}

function pyCandidates() {
  const fs = require('fs');
  const list = [];
  const add = (exe, args = []) => {
    if (!list.some((c) => c.exe === exe && c.args.join() === args.join())) list.push({ exe, args });
  };
  const local = process.env.LOCALAPPDATA || '';
  const home = process.env.USERPROFILE || '';
  const dirs = [
    path.join(local, 'Programs', 'Python'),
    path.join(local, 'Python'),
    'C:\\Program Files',
    'C:\\'
  ];
  for (const dir of dirs) {
    try {
      for (const n of fs.readdirSync(dir)) {
        if (/^python(core-)?3/i.test(n)) {
          const exe = path.join(dir, n, 'python.exe');
          if (fs.existsSync(exe)) add(exe);
        }
      }
    } catch { /* missing folder */ }
  }
  for (const c of ['anaconda3', 'miniconda3', 'Anaconda3', 'Miniconda3']) {
    const exe = path.join(home, c, 'python.exe');
    if (fs.existsSync(exe)) add(exe);
  }
  // Recent versions first (Demucs is usually installed on the newest one
  // torch supports), then the py launcher and the python on the PATH
  list.sort((a, b) => b.exe.localeCompare(a.exe, undefined, { numeric: true }));
  for (const v of ['3.13', '3.12', '3.11', '3.10']) add('py', [`-${v}`]);
  add('python');
  add('python3');
  return list;
}

function findDemucsPython() {
  if (demucsPy) return Promise.resolve(demucsPy);
  if (demucsPySearch) return demucsPySearch;
  demucsPySearch = (async () => {
    const fs = require('fs');
    // path remembered from a previous session: re-check it
    const saved = settings.demucsPython;
    if (saved && fs.existsSync(saved) && await pyTest(saved)) {
      demucsPy = saved;
      return demucsPy;
    }
    for (const c of pyCandidates()) {
      const exe = await pyTest(c.exe, c.args);
      if (exe) {
        demucsPy = exe;
        settings.demucsPython = exe;
        saveSettings();
        console.log(`[midi] stems: Demucs found → ${exe}`);
        return demucsPy;
      }
    }
    return null;
  })();
  demucsPySearch.finally(() => { demucsPySearch = null; });
  return demucsPySearch;
}

// Search started at launch, in the background: the first click on
// VOX/DRM/INST doesn't wait for torch to import
app.whenReady().then(() => setTimeout(() => { findDemucsPython(); }, 4000));

// Stems engine status for the UI: with a GPU, separation is light
// enough to run DURING the mix
ipcMain.handle('stems-info', async () => {
  const py = await findDemucsPython();
  return { ok: !!py, cuda: !!(py && demucsCuda) };
});

// --- The stems cache ---
// One folder per track: stems\<hash>\{vocals,drums,bass,other}.wav (hash:
// from the track's path). The stems of a SoundCloud track (made from its
// copy in the SoundCloud cache) go to sc-cache\stems\<hash> instead and
// leave with that copy (see scCacheMaintain): Go+ tracks' at the end of the
// session. source.json in each folder: the size and date of the file the
// stems were made from — a set that no longer matches its file is never
// served, it is made again — and when the set was last used. Size cap (⚙,
// 10 GB by default): the sets used least recently go first, at launch and
// after each new separation. Empty or half-made folders are removed.
const STEM_NAMES = ['vocals', 'drums', 'bass', 'other'];
const STEMS_DEFAULT_GB = 10;
const STEMS_RECENT_MS = 2 * 3600e3; // used this recently: never removed to make room (a deck may hold it)
const stemsRoot = () => path.join(app.getPath('userData'), 'stems');
const scStemsRoot = () => path.join(scCacheDir(), 'stems');
const stemsHash = (p) => require('crypto').createHash('md5').update(String(p)).digest('hex').slice(0, 12);
function stemsCapBytes() {
  const gb = Number(settings.stemsCacheGB);
  return (Number.isFinite(gb) && gb > 0 ? gb : STEMS_DEFAULT_GB) * 1024 ** 3;
}
const stemsRuns = new Map(); // folder → the separation filling it
const stemsUsed = new Map(); // folder → last use in this session
const stemsChildren = new Set(); // Demucs processes running

// Was the set made from the file as it is now? Same size and date — FAT32
// USB sticks keep dates to 2 s, and shift them by an hour when daylight
// saving time starts or ends
function stemsSourceMatches(src, st) {
  if (!src || src.size !== st.size) return false;
  const d = Math.abs(Number(src.mtimeMs) - st.mtimeMs);
  return d <= 2000 || Math.abs(d - 3600e3) <= 2000;
}
// Length of a WAV file, from its header — or null
async function wavDuration(file) {
  let fh = null;
  try {
    fh = await fsp.open(file, 'r');
    const b = Buffer.alloc(4096);
    const { bytesRead } = await fh.read(b, 0, b.length, 0);
    if (bytesRead < 12 || b.toString('ascii', 0, 4) !== 'RIFF' || b.toString('ascii', 8, 12) !== 'WAVE') return null;
    let rate = 0;
    for (let off = 12; off + 8 <= bytesRead;) {
      const id = b.toString('ascii', off, off + 4);
      const size = b.readUInt32LE(off + 4);
      if (id === 'fmt ' && off + 20 <= bytesRead) rate = b.readUInt32LE(off + 16); // bytes per second
      if (id === 'data') return rate > 0 ? size / rate : null;
      off += 8 + size + (size & 1);
    }
    return null;
  } catch {
    return null;
  } finally {
    if (fh) await fh.close().catch(() => {});
  }
}
// Length of an audio file from its headers and tags only — never a scan of
// the whole file: this runs in the main process, next to the LAN server —
// or null (unknown: e.g. OpenMix's own recordings)
async function mediaDuration(file) {
  try {
    const mm = await import('music-metadata'); // ESM package: dynamic import
    const meta = await mm.parseFile(file, { duration: false, skipCovers: true });
    const d = meta && meta.format && meta.format.duration;
    return Number.isFinite(d) && d > 0 ? d : null;
  } catch {
    return null;
  }
}
function stemsNoteUse(dir, src) {
  const now = Date.now();
  stemsUsed.set(dir, now);
  fsp.writeFile(path.join(dir, 'source.json'), JSON.stringify({ ...src, used: now })).catch(() => {});
}
// The set in `dir` can be served for `file` (stat: st): complete, and made
// from the file as it is now. A set from an older version has no
// source.json: its length is checked once against the file's (a 30 s
// SoundCloud preview's stems for the full track, another version of the
// file…), then it gets one.
async function stemsCacheValid(dir, stems, file, st) {
  for (const n of STEM_NAMES) {
    try {
      await fsp.access(stems[n]);
    } catch {
      return false;
    }
  }
  let src = null;
  try {
    src = parseJsonObject(await fsp.readFile(path.join(dir, 'source.json'), 'utf8'));
  } catch { /* an older set */ }
  if (src && src.size != null) {
    if (!stemsSourceMatches(src, st)) return false;
  } else {
    const [have, want] = await Promise.all([wavDuration(stems.vocals), mediaDuration(file)]);
    if (have && want && Math.abs(have - want) > Math.max(3, want * 0.03)) return false;
    src = { size: st.size, mtimeMs: st.mtimeMs, duration: want || have || null, at: Date.now() };
  }
  stemsNoteUse(dir, src);
  return true;
}

ipcMain.handle('stems-separate', (_e, trackPath) => {
  const file = readablePath(trackPath);
  if (!file) return { ok: false, error: 'This file can’t be separated' };
  // (the folder is named from the path as the page gives it: the name
  // older versions used)
  const root = isInside(scCacheDir(), file) ? scStemsRoot() : stemsRoot();
  const hash = stemsHash(trackPath);
  const finalDir = path.join(root, hash);
  // the same track asked for twice (two decks): one separation
  if (stemsRuns.has(finalDir)) return stemsRuns.get(finalDir);
  const job = stemsSeparate(file, root, hash, finalDir).finally(() => stemsRuns.delete(finalDir));
  stemsRuns.set(finalDir, job);
  return job;
});

async function stemsSeparate(file, root, hash, finalDir) {
  const { spawn } = require('child_process');
  try {
    const st = await fsp.stat(file);
    const stems = {};
    for (const n of STEM_NAMES) stems[n] = path.join(finalDir, `${n}.wav`);
    if (await stemsCacheValid(finalDir, stems, file, st)) return { ok: true, stems };
    // a stale or half-made set is never served: it goes, and is made again
    await fsp.rm(finalDir, { recursive: true, force: true });

    const py = await findDemucsPython();
    if (!py) {
      return {
        ok: false,
        error: 'Demucs not found — install it with “py -m pip install demucs” then try again'
      };
    }
    await fsp.mkdir(root, { recursive: true });
    const tmpOut = path.join(root, `tmp-${hash}`);
    await fsp.rm(tmpOut, { recursive: true, force: true });
    const result = await new Promise((resolve) => {
      // Forced UTF-8: a title with "—" or "ä" crashed Demucs's console
      // output on Windows (cp1252 encoding)
      const p = spawn(py, ['-m', 'demucs', '-n', 'htdemucs', '-o', tmpOut, file], {
        windowsHide: true,
        env: { ...process.env, PYTHONIOENCODING: 'utf-8', PYTHONUTF8: '1' }
      });
      stemsChildren.add(p);
      // LOW PRIORITY: Demucs must NEVER steal CPU from the playing audio —
      // otherwise the sound crackles and the controller responds seconds
      // late during separation
      try { require('os').setPriority(p.pid, 19); } catch { /* already dead */ }
      let err = '';
      p.stderr.on('data', (d) => { err = (err + d).slice(-4000); });
      p.on('error', () => { stemsChildren.delete(p); resolve({ code: -1, err: 'python not found' }); });
      p.on('close', (code) => { stemsChildren.delete(p); resolve({ code, err }); });
    });
    if (result.code !== 0) {
      const last = String(result.err || '').trim().split(/\r?\n/).filter(Boolean).pop() || '';
      console.log(`[midi] stems: Demucs failed (${result.code}) ${last}`);
      await fsp.rm(tmpOut, { recursive: true, force: true }).catch(() => {});
      // the remembered python no longer works (uninstalled?): search again
      if (result.code === -1) { demucsPy = null; delete settings.demucsPython; }
      return { ok: false, error: `Demucs failed${last ? ` — ${last.slice(0, 140)}` : ''}` };
    }
    if (wiping) throw new Error('cancelled');
    // Output folder: Demucs names it after the file — take the one it
    // actually created (no guessing about dots/accents)
    const modelDir = path.join(tmpOut, 'htdemucs');
    const sub = (await fsp.readdir(modelDir).catch(() => []))[0];
    const src = sub ? path.join(modelDir, sub) : path.join(modelDir, path.parse(file).name);
    // The set's folder only exists once the stems are there: a failed run
    // leaves nothing behind
    await fsp.mkdir(finalDir, { recursive: true });
    for (const n of STEM_NAMES) {
      // same folder tree: moved, not copied (4 × 50 MB written once)
      const from = path.join(src, `${n}.wav`);
      await fsp.rename(from, stems[n]).catch(() => fsp.copyFile(from, stems[n]));
    }
    await fsp.rm(tmpOut, { recursive: true, force: true });
    stemsNoteUse(finalDir, { size: st.size, mtimeMs: st.mtimeMs, duration: await wavDuration(stems.vocals), at: Date.now() });
    stemsPruneSoon();
    return { ok: true, stems };
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
}

// The complete sets under a stems folder → [{ dir, bytes, used }]. With
// tidy, what is useless goes on the way: empty or half-made folders, and
// the temporary folders of runs that crashed.
async function stemsScan(root, tidy = true) {
  const out = [];
  let names = [];
  try {
    names = await fsp.readdir(root, { withFileTypes: true });
  } catch {
    return out;
  }
  const drop = (dir) => (tidy ? fsp.rm(dir, { recursive: true, force: true }).catch(() => {}) : null);
  for (const d of names) {
    if (!d.isDirectory()) continue;
    const dir = path.join(root, d.name);
    const tmp = /^tmp-([0-9a-f]{12})$/.exec(d.name);
    if (tmp) {
      if (!stemsRuns.has(path.join(root, tmp[1]))) await drop(dir);
      continue;
    }
    if (!/^[0-9a-f]{12}$/.test(d.name) || stemsRuns.has(dir)) continue;
    let bytes = 0;
    let made = 0;
    let complete = true;
    for (const n of STEM_NAMES) {
      try {
        const s = await fsp.stat(path.join(dir, `${n}.wav`));
        bytes += s.size;
        made = Math.max(made, s.mtimeMs);
      } catch {
        complete = false;
      }
    }
    if (!complete) {
      await drop(dir);
      continue;
    }
    let used = Math.max(made, stemsUsed.get(dir) || 0);
    try {
      const src = parseJsonObject(await fsp.readFile(path.join(dir, 'source.json'), 'utf8'));
      if (src) used = Math.max(used, Number(src.used) || 0);
    } catch { /* an older set: its date */ }
    out.push({ dir, bytes, used });
  }
  return out;
}
// Brings the stems (local files' and SoundCloud's) under `cap` bytes, the
// sets used least recently first → { bytes (left), sets, freed }. keepRecent:
// a set used in the last hours stays (the explicit "Clear" removes it too).
async function stemsPrune(cap = stemsCapBytes(), keepRecent = true) {
  const now = Date.now();
  const sets = [...await stemsScan(stemsRoot()), ...await stemsScan(scStemsRoot())];
  let bytes = sets.reduce((a, s) => a + s.bytes, 0);
  let left = sets.length;
  let freed = 0;
  sets.sort((a, b) => a.used - b.used);
  for (const s of sets) {
    if (bytes <= cap) break;
    if (stemsRuns.has(s.dir) || (keepRecent && now - Math.max(s.used, stemsUsed.get(s.dir) || 0) < STEMS_RECENT_MS)) continue;
    try {
      await fsp.rm(s.dir, { recursive: true, force: true });
      bytes -= s.bytes;
      freed += s.bytes;
      left--;
      stemsUsed.delete(s.dir);
    } catch { /* in use: next time */ }
  }
  return { bytes, sets: left, freed };
}
// One cleanup at a time; after a separation, a few seconds later
let stemsJobs = Promise.resolve();
function stemsTask(fn) {
  const job = stemsJobs.then(fn);
  stemsJobs = job.catch((err) => console.warn('[stems] cache cleanup:', err && err.message));
  return job;
}
let stemsPruneTimer = null;
function stemsPruneSoon() {
  clearTimeout(stemsPruneTimer);
  stemsPruneTimer = setTimeout(() => stemsTask(() => stemsPrune()).catch(() => {}), 5000);
}
// Moved or renamed files (organizing in the explorer) keep their stems:
// the sets follow them. moves: [{ from, to }], paths as the page has them.
async function stemsFollow(moves) {
  for (const m of moves || []) {
    if (!m || !m.from || !m.to) continue;
    const from = path.join(stemsRoot(), stemsHash(m.from));
    const to = path.join(stemsRoot(), stemsHash(m.to));
    if (from === to || stemsRuns.has(from)) continue;
    try {
      await fsp.access(from);
      await fsp.rename(from, to); // (refused when the destination already has a set: kept as it is)
    } catch { /* no stems for that file */ }
  }
}

// ---------------------------------------------------------------------------
// yt-dlp: downloading from YouTube, SoundCloud and any site yt-dlp
// knows. OpenMix keeps ITS OWN copy (official release, installed once
// from GitHub with the user's consent): relying on a yt-dlp "found" on
// the PATH means getting broken by the first program that slips another
// one in front (happened with Python and the stems).
// Nothing is re-encoded: we keep the best original audio stream (m4a if
// possible, playable everywhere, decks included).
// ---------------------------------------------------------------------------
const YTDLP_ASSET = process.platform === 'win32' ? 'yt-dlp.exe'
  : process.platform === 'darwin' ? 'yt-dlp_macos' : 'yt-dlp_linux';
const YTDLP_URL = `https://github.com/yt-dlp/yt-dlp/releases/latest/download/${YTDLP_ASSET}`;
const ytdlpManaged = () => path.join(app.getPath('userData'), 'bin',
  process.platform === 'win32' ? 'yt-dlp.exe' : 'yt-dlp');
// OpenMix's NATIVE MUSIC FOLDER: receives downloads, always at the top
// of the explorer. Music\OpenMix by default, movable (⚙).
const ytdlpOutDir = () => settings.dlRoot || path.join(app.getPath('music'), 'OpenMix');
app.whenReady().then(() => fsp.mkdir(ytdlpOutDir(), { recursive: true }).catch(() => {}));

// Is a path INSIDE the native folder? (we never write anywhere else)
function insideDlRoot(p) {
  const rel = path.relative(ytdlpOutDir(), String(p || ''));
  return !!p && !rel.startsWith('..') && !path.isAbsolute(rel);
}
const cleanSeg = (s) => String(s || '').replace(/[<>:"/\\|?*\x00-\x1F]/g, '_').replace(/[. ]+$/, '').trim().slice(0, 80);

// Subfolders of the native folder (3 levels), to choose where to file
ipcMain.handle('dl-info', async () => {
  const rootDir = ytdlpOutDir();
  await fsp.mkdir(rootDir, { recursive: true }).catch(() => {});
  const folders = [];
  const walkDirs = async (dir, rel, depth) => {
    if (depth > 3 || folders.length > 300) return;
    let entries = [];
    try { entries = await fsp.readdir(dir, { withFileTypes: true }); } catch { return; }
    const dirs = entries.filter((e) => e.isDirectory() && !e.name.startsWith('.'))
      .sort((a, b) => a.name.localeCompare(b.name, 'fr', { sensitivity: 'base' }));
    for (const e of dirs) {
      const r = rel ? `${rel}/${e.name}` : e.name;
      folders.push({ rel: r, path: path.join(dir, e.name) });
      await walkDirs(path.join(dir, e.name), r, depth + 1);
    }
  };
  await walkDirs(rootDir, '', 1);
  return { root: rootDir, folders };
});

// New folder ("House" or "House/Deep") in the native folder
// (parent = folder to create it in — the explorer creates INSIDE the open folder)
ipcMain.handle('dl-mkdir', async (_e, rel, parent) => {
  const segs = String(rel || '').split(/[\\/]+/).map(cleanSeg).filter(Boolean);
  if (!segs.length) return { ok: false, error: 'empty name' };
  const base = parent && (insideDlRoot(parent) || isDlRoot(parent)) ? parent : ytdlpOutDir();
  const dir = path.join(base, ...segs);
  if (!insideDlRoot(dir)) return { ok: false, error: 'outside' };
  await fsp.mkdir(dir, { recursive: true });
  return { ok: true, path: dir, rel: path.relative(ytdlpOutDir(), dir).split(path.sep).join('/') };
});

// --- ORGANIZING inside the native folder (explorer drag and drop) ---
// Everything stays INSIDE the native folder: nothing is ever written,
// moved or trashed anywhere else.
const isDlRoot = (p) => !!p && path.resolve(p) === path.resolve(ytdlpOutDir());
// Free name in destDir: "Name (2)", "Name (3)"…
async function freeName(destDir, base, ext = '') {
  let target = path.join(destDir, base + ext);
  for (let k = 2; k < 200; k++) {
    try { await fsp.access(target); } catch { return target; }
    target = path.join(destDir, `${base} (${k})${ext}`);
  }
  return target;
}
// Audio files in a folder (recursive): their analysis key follows the move
async function audioUnder(dir, max = 5000) {
  const out = [];
  const walk = async (d) => {
    if (out.length >= max) return;
    let entries = [];
    try { entries = await fsp.readdir(d, { withFileTypes: true }); } catch { return; }
    for (const e of entries) {
      const p = path.join(d, e.name);
      if (e.isDirectory()) await walk(p);
      else if (AUDIO_EXT.has(path.extname(e.name).toLowerCase())) {
        try {
          const st = await fsp.stat(p);
          out.push({ path: p, size: st.size, mtime: st.mtimeMs });
        } catch { /* file vanished */ }
      }
    }
  };
  await walk(dir);
  return out;
}
const remapMoves = (files, from, to) => files.map((f) => ({
  from: f.path, to: path.join(to, path.relative(from, f.path)), size: f.size, mtime: f.mtime
}));

// Move a FOLDER into another (both inside the native folder)
ipcMain.handle('dl-move-dir', async (_e, src, destDir) => {
  try {
    if (!insideDlRoot(src) || isDlRoot(src)) return { ok: false, error: 'outside' };
    if (!insideDlRoot(destDir) && !isDlRoot(destDir)) return { ok: false, error: 'outside' };
    const rel = path.relative(src, destDir);
    if (!rel || (!rel.startsWith('..') && !path.isAbsolute(rel))) return { ok: false, error: 'into itself' };
    if (path.resolve(path.dirname(src)) === path.resolve(destDir)) return { ok: false, error: 'same folder' };
    const files = await audioUnder(src);
    const target = await freeName(destDir, path.basename(src));
    await fsp.rename(src, target);
    const moves = remapMoves(files, src, target);
    await stemsFollow(moves);
    return { ok: true, path: target, name: path.basename(target), moves };
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

// Rename an audio file or a folder in the native folder
ipcMain.handle('dl-rename', async (_e, p, newName) => {
  try {
    if (!insideDlRoot(p) || isDlRoot(p)) return { ok: false, error: 'outside' };
    const st = await fsp.stat(p);
    let name = cleanSeg(newName);
    if (!name) return { ok: false, error: 'empty name' };
    const ext = path.extname(p);
    // an audio file keeps its extension, even if it wasn't retyped
    if (!st.isDirectory() && path.extname(name).toLowerCase() !== ext.toLowerCase()) name += ext;
    const target = path.join(path.dirname(p), name);
    if (path.resolve(target) === path.resolve(p)) return { ok: false, error: 'same name' };
    try {
      await fsp.access(target);
      // (Windows: changing only the case targets the "same" file)
      if (target.toLowerCase() !== p.toLowerCase()) return { ok: false, error: 'exists' };
    } catch { /* free */ }
    const files = st.isDirectory() ? await audioUnder(p) : [{ path: p, size: st.size, mtime: st.mtimeMs }];
    await fsp.rename(p, target);
    const moves = st.isDirectory()
      ? remapMoves(files, p, target)
      : [{ from: p, to: target, size: st.size, mtime: st.mtimeMs }];
    await stemsFollow(moves);
    return { ok: true, path: target, name: path.parse(target).name, dir: st.isDirectory(), moves };
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

// To the RECYCLE BIN (recoverable) — only inside the native folder
ipcMain.handle('dl-trash', async (_e, p) => {
  try {
    if (!insideDlRoot(p) || isDlRoot(p)) return { ok: false, error: 'outside' };
    await require('electron').shell.trashItem(p);
    return { ok: true };
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

// Choose another location for the native folder
ipcMain.handle('dl-choose-root', async () => {
  const r = await dialog.showOpenDialog(win, {
    title: 'OpenMix music folder (downloads)',
    defaultPath: ytdlpOutDir(),
    properties: ['openDirectory', 'createDirectory']
  });
  if (r.canceled || !r.filePaths[0]) return { ok: false };
  settings.dlRoot = r.filePaths[0];
  await saveSettings();
  return { ok: true, root: settings.dlRoot };
});

// FILE an audio file into a folder of the native folder: ALWAYS MOVED,
// wherever it comes from — never a copy, never a duplicate (David's request:
// "we don't do copy-paste"). Same file already at the destination (same name,
// same size): the original goes to the RECYCLE BIN instead of creating "(2)".
// Only audio files are filed, and never one from OpenMix's data folder
// (settings, cookies, caches) unless the music folder itself was put there.
ipcMain.handle('dl-place', async (_e, src, destDir) => {
  let target = null;
  let copied = false;
  try {
    if (typeof src !== 'string' || typeof destDir !== 'string' || !path.isAbsolute(src)) {
      return { ok: false, error: 'outside' };
    }
    const file = path.resolve(src);
    // (a code: the page has the message)
    if (!AUDIO_EXT.has(path.extname(file).toLowerCase())) return { ok: false, error: 'not_audio' };
    if (isInside(app.getPath('userData'), file) && !insideDlRoot(file)) return { ok: false, error: 'outside' };
    if (!insideDlRoot(destDir) && !isDlRoot(destDir)) return { ok: false, error: 'outside' };
    await fsp.mkdir(destDir, { recursive: true });
    if (path.resolve(path.dirname(file)) === path.resolve(destDir)) return { ok: false, error: 'same folder' };
    const st0 = await fsp.stat(file);
    if (!st0.isFile()) return { ok: false, error: 'not a file' };
    target = path.join(destDir, path.basename(file));
    const same = await fsp.stat(target).catch(() => null);
    if (same && same.isFile() && same.size === st0.size) {
      await require('electron').shell.trashItem(file);
      return { ok: true, moved: true, dedup: true, path: target, name: path.parse(target).name, size: same.size, mtime: same.mtimeMs };
    }
    if (same) target = await freeName(destDir, path.parse(file).name, path.parse(file).ext);
    try {
      await fsp.rename(file, target);
    } catch (err) {
      if (err.code !== 'EXDEV') throw err;
      // other drive: copy (same date → the analysis key stays valid)
      // then delete the original; if that fails, the copy is removed
      copied = true;
      await fsp.copyFile(file, target);
      await fsp.utimes(target, st0.atime, st0.mtime).catch(() => {});
      await fsp.unlink(file);
    }
    const st = await fsp.stat(target);
    await stemsFollow([{ from: src, to: target }]);
    return { ok: true, moved: true, path: target, name: path.parse(target).name, size: st.size, mtime: st.mtimeMs };
  } catch (err) {
    if (copied && target) await fsp.unlink(target).catch(() => {});
    const busy = err && (err.code === 'EBUSY' || err.code === 'EPERM');
    return { ok: false, error: busy ? 'file in use' : String(err.message || err) };
  }
});
let ytdlpCmd = null;          // { exe, args, source, version }
const ytdlpJobs = new Map();  // id → running process

function ytdlpVersion(exe, args = []) {
  const { spawn } = require('child_process');
  return new Promise((resolve) => {
    let out = '';
    let done = false;
    const finish = (v) => { if (!done) { done = true; resolve(v); } };
    let p;
    try {
      p = spawn(exe, [...args, '--version'], { windowsHide: true });
    } catch { finish(null); return; }
    const t = setTimeout(() => { try { p.kill(); } catch { /* nothing */ } finish(null); }, 30000);
    p.stdout.on('data', (d) => { out += d; });
    p.on('error', () => { clearTimeout(t); finish(null); });
    p.on('close', (code) => {
      clearTimeout(t);
      const v = out.trim().split(/\r?\n/).pop();
      finish(code === 0 && v ? v : null);
    });
  });
}

async function findYtDlp(force = false) {
  if (ytdlpCmd && !force) return ytdlpCmd;
  const fs = require('fs');
  const cands = [];
  if (fs.existsSync(ytdlpManaged())) cands.push({ exe: ytdlpManaged(), args: [], source: 'openmix' });
  if (settings.ytdlpPath && fs.existsSync(settings.ytdlpPath)) cands.push({ exe: settings.ytdlpPath, args: [], source: 'custom' });
  cands.push({ exe: 'yt-dlp', args: [], source: 'system' });
  for (const c of cands) {
    const v = await ytdlpVersion(c.exe, c.args);
    if (v) {
      ytdlpCmd = { ...c, version: v };
      return ytdlpCmd;
    }
  }
  ytdlpCmd = null;
  return null;
}

// --- VST3 PLUGINS (inserts on the decks, see src/js/vst.js) ---
// Native host built from native/vsthost (npm run build:vst); in the
// installer it sits next to app.asar (asarUnpack).
function vstModulePath() {
  return path.join(__dirname, 'native', 'vsthost', 'build', 'Release', 'openmix_vsthost.node')
    .replace(`app.asar${path.sep}`, `app.asar.unpacked${path.sep}`);
}
// Standard VST3 folders (system-wide and per-user) + the folders added in ⚙
function vstFolders() {
  const std = path.join(process.env.CommonProgramFiles || 'C:\\Program Files\\Common Files', 'VST3');
  // per-user installs (e.g. TDR Kotelnikov): the same folder engine-main.js trusts
  const user = process.env.LOCALAPPDATA ? path.join(process.env.LOCALAPPDATA, 'Programs', 'Common', 'VST3') : null;
  const extra = Array.isArray(settings.vstFolders) ? settings.vstFolders : [];
  // OPENMIX_VST_PATH (folders separated by ;) — developers, test plugins
  const env = (process.env.OPENMIX_VST_PATH || '').split(';').filter(Boolean);
  return [...new Set([std, user, ...extra, ...env].filter(Boolean))];
}

ipcMain.handle('vst-info', async () => {
  if (process.platform !== 'win32') return { available: false, reason: 'Windows only for now' };
  // VST3 mode off (see vstMode): no worker, no plugin scan
  if (!vstMode) return { available: false, reason: 'disabled' };
  const modulePath = vstModulePath();
  try {
    await fsp.access(modulePath);
  } catch {
    // 'missing' (a code: the page has the message) in a build without the
    // host; the developer's hint only under npm start
    return {
      available: false,
      reason: app.isPackaged ? 'missing' : 'native host not built (npm run build:vst)'
    };
  }
  let owner = null;
  try { owner = win.getNativeWindowHandle().readBigUInt64LE(0).toString(); } catch { /* no owner */ }
  return { available: true, modulePath, owner, folders: vstFolders() };
});

// The ⚙ switch: `enabled` is the saved choice, `active` the mode this
// launch runs in (they differ until OpenMix restarts), `relaunch` false when
// OpenMix can't restart itself (the portable build, see isPortableCopy)
const vstModeInfo = () => ({
  supported: process.platform === 'win32',
  enabled: settings.vstEnabled === true,
  active: vstMode,
  relaunch: !isPortableCopy()
});
const vstModeChangePending = () => process.platform === 'win32' && (settings.vstEnabled === true) !== vstMode;
ipcMain.handle('vst-mode', () => vstModeInfo());

// Turning VST3 mode on gives up the window's sandbox from the next launch,
// so main asks the user itself, in a native dialog the page can't click.
// The page only supplies the wording (its i18n texts): plain strings,
// capped, and no '&' in the buttons (on Windows it gives a button an access
// key, so a keypress could answer). Turning the mode off needs no question,
// nor ticking it back while this launch still runs in VST3 mode (that only
// cancels the pending change).
// (also used by "Delete all my OpenMix data": fallback = the English title
// and button when the page sends none)
function confirmDialogFrom(texts, fallback) {
  const o = texts && typeof texts === 'object' ? texts : {};
  const text = (v, max) => (typeof v === 'string' ? v.replace(/[\0-\x08\x0B-\x1F\x7F]/g, ' ').trim().slice(0, max) : '');
  const label = (v, fb) => text(v, 40).replace(/[&\s]+/g, ' ').trim() || fb;
  return {
    type: 'warning',
    title: 'OpenMix',
    message: text(o.title, 200) || fallback.title,
    detail: text(o.detail, fallback.detailMax || 500),
    buttons: [label(o.cancel, 'Cancel'), label(o.ok, fallback.ok)],
    defaultId: 0,
    cancelId: 0,
    noLink: true
  };
}
function vstConfirmDialog(texts) {
  return confirmDialogFrom(texts, { title: 'Enable VST3 plugins?', ok: 'Enable' });
}
let vstConfirmOpen = false;
ipcMain.handle('vst-set-enabled', async (_e, on, texts) => {
  if (process.platform !== 'win32') return vstModeInfo();
  const enable = on === true;
  if (enable && settings.vstEnabled !== true && !vstMode) {
    if (vstConfirmOpen) return vstModeInfo();
    vstConfirmOpen = true;
    let choice = 0;
    try {
      choice = (await dialog.showMessageBox(win, vstConfirmDialog(texts))).response;
    } catch {
      choice = 0; // no dialog: nothing changes
    } finally {
      vstConfirmOpen = false;
    }
    if (choice !== 1) return vstModeInfo();
  }
  if ((settings.vstEnabled === true) !== enable) {
    settings.vstEnabled = enable;
    await saveSettings();
  }
  return vstModeInfo();
});

// True when this copy was started by the portable build's exe. Its launcher
// sets this variable and unpacks OpenMix into a folder of %TEMP% whose name
// is fixed when the exe is built (the same folder at every launch), then
// deletes that folder as soon as OpenMix exits. A restart through it would
// race that deletion: the old launcher empties the folder while the new one
// empties it and unpacks into it again, and the new OpenMix can start
// broken. So the portable build never restarts itself: the user closes it
// and starts it again. (An installed OpenMix started from another portable
// app inherits the variable, but doesn't run from Temp.)
function isPortableCopy() {
  const exe = process.env.PORTABLE_EXECUTABLE_FILE;
  if (!app.isPackaged || !exe || !path.isAbsolute(exe)) return false;
  try {
    const real = require('fs').realpathSync.native;
    if (!isInside(real(require('os').tmpdir()), real(process.execPath))) return false;
  } catch { /* can't tell: trust the launcher */ }
  return true;
}

// Restart asked by the page to apply a VST3 mode change (⚙), and for
// nothing else, once it has saved its state: the decks come back paused
// where they were (restore-once). The portable build gets { manual: true }
// and nothing is done (see isPortableCopy): the saved choice applies when
// the user starts it again.
ipcMain.handle('app-restart', async () => {
  if (!vstModeChangePending()) return false;
  if (isPortableCopy()) return { manual: true };
  if (restarting) return true;
  restarting = true;
  try {
    await fsp.writeFile(path.join(app.getPath('userData'), 'restore-once'), '');
  } catch { /* the decks start empty */ }
  // the library and settings writes still queued end first (app.exit would
  // cut them); a disk that hangs doesn't keep OpenMix from restarting
  await Promise.race([jsonStoresIdle(), sleep(15000)]);
  try { session.defaultSession.flushStorageData(); } catch { /* nothing to write */ }
  setTimeout(() => {
    // (app.exit skips will-quit: this launch's Go+ copies go now)
    scCachePurgeSession();
    try { app.relaunch(); } catch { /* closes without restarting: the decks come back at the next start */ }
    app.exit(0);
  }, 300);
  return true;
});

// Every *.vst3 (bundle folder or single file) under the VST3 folders
ipcMain.handle('vst-list-files', async () => {
  const out = [];
  const walk = async (dir, depth) => {
    if (depth > 6 || out.length > 2000) return;
    let entries = [];
    try { entries = await fsp.readdir(dir, { withFileTypes: true }); } catch { return; }
    for (const e of entries) {
      const p = path.join(dir, e.name);
      if (e.name.toLowerCase().endsWith('.vst3')) out.push(p);
      else if (e.isDirectory()) await walk(p, depth + 1);
    }
  };
  for (const f of vstFolders()) await walk(f, 0);
  return out;
});

ipcMain.handle('vst-add-folder', async () => {
  const r = await dialog.showOpenDialog(win, { title: 'VST3 plugin folder', properties: ['openDirectory'] });
  if (r.canceled || !r.filePaths[0]) return { ok: false, folders: vstFolders() };
  settings.vstFolders = [...new Set([...(settings.vstFolders || []), r.filePaths[0]])];
  await saveSettings();
  return { ok: true, folders: vstFolders() };
});

ipcMain.handle('ytdlp-status', async () => {
  const c = await findYtDlp();
  return c ? { ok: true, version: c.version, source: c.source, dir: ytdlpOutDir() } : { ok: false, dir: ytdlpOutDir() };
});

// Installs (or updates) OpenMix's copy: the LATEST official release,
// published by the yt-dlp project on GitHub
ipcMain.handle('ytdlp-install', async () => {
  try {
    const dest = ytdlpManaged();
    await fsp.mkdir(path.dirname(dest), { recursive: true });
    const r = await fetch(YTDLP_URL);
    if (!r.ok) throw new Error(`GitHub HTTP ${r.status}`);
    const buf = Buffer.from(await r.arrayBuffer());
    if (buf.length < 1000000) throw new Error('download too small');
    const tmp = `${dest}.part`;
    await fsp.writeFile(tmp, buf);
    if (process.platform !== 'win32') await fsp.chmod(tmp, 0o755);
    await fsp.rm(dest, { force: true });
    await fsp.rename(tmp, dest);
    const c = await findYtDlp(true);
    if (!c) throw new Error('yt-dlp does not start');
    console.log(`[midi] yt-dlp ${c.version} installed (${dest})`);
    return { ok: true, version: c.version, source: c.source };
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

// "Artist - Title" file name (the library splits on the 1st dash)
const ytClean = (s) => String(s || '').replace(/[<>:"/\\|?*\x00-\x1F]/g, '_').replace(/\s+/g, ' ').trim().slice(0, 150);

ipcMain.handle('ytdlp-download', async (e, url, id, destDir, opts = {}) => {
  const { spawn } = require('child_process');
  const c = await findYtDlp();
  if (!c) return { ok: false, error: 'yt-dlp not installed' };
  if (!/^https?:\/\//i.test(String(url || ''))) return { ok: false, error: 'bad url' };
  // folder chosen by the user, provided it is INSIDE the native folder
  const outDir = destDir && insideDlRoot(destDir) ? destDir : ytdlpOutDir();
  await fsp.mkdir(outDir, { recursive: true });
  const send = (msg) => { try { e.sender.send('ytdlp-progress', { id, ...msg }); } catch { /* window closed */ } };
  // Signed-in YouTube account (age-restricted videos), for YouTube links
  // only, and only on the retry of a video that needs it (opts.useAccount,
  // opts.browserCookies: see ytDownload in app.js). Its plain-text copy
  // goes when the run ends (ytCookiesDone, below).
  const cookies = await ytCookiesFor(String(url), !!(opts && opts.browserCookies), !!(opts && opts.useAccount));
  // YouTube now requires a JavaScript runtime: we lend yt-dlp the Node.js
  // BUNDLED with Electron (ELECTRON_RUN_AS_NODE) — nothing to install
  const args = [
    ...c.args,
    '--js-runtimes', `node:${process.execPath}`,
    ...cookies.args,
    '--no-playlist',            // a video with &list=: only the video
    '--newline', '--progress', '--no-colors', '--encoding', 'utf-8',
    '-f', 'bestaudio[ext=m4a]/bestaudio/best',
    '--windows-filenames', '--trim-filenames', '200', // (yt-dlp counts the whole PATH)
    '-o', path.join(outDir, '%(title)s.%(ext)s'),
    '--print', 'after_move:OMFILE\t%(filepath)s\t%(uploader)s\t%(title)s',
    String(url)
  ];
  const files = [];
  let lastErr = '';
  let code = -1;
  let cancelled = false;
  try {
    code = await new Promise((resolve) => {
      let p;
      try {
        p = spawn(c.exe, args, {
          windowsHide: true,
          env: { ...process.env, PYTHONIOENCODING: 'utf-8', ELECTRON_RUN_AS_NODE: '1' }
        });
      } catch (err) {
        lastErr = String(err.message || err);
        resolve(-1);
        return;
      }
      ytdlpJobs.set(id, p);
      try { require('os').setPriority(p.pid, 10); } catch { /* nothing */ }
      let item = 1;
      let of = 1;
      let title = '';
      const onLine = (line) => {
        const l = line.trim();
        if (!l) return;
        let m;
        if (l.startsWith('OMFILE\t')) {
          const [, fp, up, ti] = l.split('\t');
          files.push({ fp, up, ti });
        } else if ((m = l.match(/^\[download\] Downloading item (\d+) of (\d+)/))) {
          item = +m[1];
          of = +m[2];
          send({ item, of, pct: 0, title });
        } else if ((m = l.match(/^\[download\] Destination: (.+)$/))) {
          title = path.parse(m[1]).name;
          send({ item, of, pct: 0, title });
        } else if ((m = l.match(/^\[download\]\s+([\d.]+)%/))) {
          send({ item, of, pct: +m[1], title });
        } else if ((m = l.match(/^\[download\] (.+) has already been downloaded/))) {
          files.push({ fp: m[1].trim(), up: '', ti: path.parse(m[1].trim()).name });
        } else if (/^ERROR:/.test(l)) {
          lastErr = l.replace(/^ERROR:\s*/, '');
        }
      };
      let bufOut = '';
      let bufErr = '';
      p.stdout.on('data', (d) => {
        bufOut += d;
        const parts = bufOut.split(/\r?\n/);
        bufOut = parts.pop();
        parts.forEach(onLine);
      });
      p.stderr.on('data', (d) => {
        bufErr += d;
        const parts = bufErr.split(/\r?\n/);
        bufErr = parts.pop();
        parts.forEach(onLine);
      });
      p.on('error', (err) => { lastErr = String(err.message || err); resolve(-1); });
      p.on('close', (cd) => {
        if (bufOut) onLine(bufOut);
        if (bufErr) onLine(bufErr);
        resolve(cd);
      });
    });
    cancelled = !!(ytdlpJobs.get(id) && ytdlpJobs.get(id)._omCancelled);
  } finally {
    ytdlpJobs.delete(id);
    // a cancelled run (killed) may have left its copy half-written: the
    // stored jar is only updated from a run that went to its end
    await ytCookiesDone(cookies, !cancelled && code !== -1);
  }
  if (cancelled) return { ok: false, cancelled: true, error: 'cancelled' };
  // Rename to "Artist - Title" when the title doesn't include the artist
  const out = [];
  for (const f of files) {
    let fp = f.fp;
    try {
      const ext = path.extname(fp);
      const base = path.parse(fp).name;
      if (f.up && !/ - /.test(base) && !/ - /.test(f.ti || '')) {
        const target = path.join(path.dirname(fp), `${ytClean(f.up)} - ${ytClean(base)}${ext}`);
        try {
          await fsp.access(target);
        } catch {
          await fsp.rename(fp, target);
          fp = target;
        }
      }
      const st = await fsp.stat(fp);
      out.push({ path: fp, name: path.parse(fp).name, size: st.size, mtime: st.mtimeMs });
    } catch { /* file not found: ignored */ }
  }
  if (!out.length) {
    return { ok: false, error: lastErr || (code === 0 ? 'nothing downloaded' : `yt-dlp exit ${code}`) };
  }
  return { ok: true, files: out, dir: outDir, partial: code !== 0 ? lastErr : null };
});

// YouTube SEARCH (yt-dlp "ytsearch"): titles, channel, duration,
// thumbnail — without downloading anything. A public search needs no
// account: only when YouTube asks for a sign-in (bot check) is it tried
// again, once, with the OpenMix sign-in (never the browser's session).
const YT_SIGNIN_ERR_RE = /sign in|not a bot|confirm you|login required|--cookies/i;
ipcMain.handle('ytdlp-search', async (_e, query, n = 20) => {
  const c = await findYtDlp();
  if (!c) return { ok: false, error: 'yt-dlp not installed' };
  const q = String(query || '').trim().slice(0, 200);
  if (!q) return { ok: true, items: [] };
  const count = Math.max(1, Math.min(40, n | 0));
  let r = await ytdlpSearchRun(c, [], count, q);
  if (!r.ok && YT_SIGNIN_ERR_RE.test(r.error || '')) {
    const cookies = await ytCookiesFor(null, false, true);
    if (cookies.args.length) {
      try {
        r = await ytdlpSearchRun(c, cookies.args, count, q);
      } finally {
        await ytCookiesDone(cookies, !r.killed);
      }
    }
  }
  delete r.killed;
  return r;
});
// One search run → { ok, items } or { ok: false, error }; killed: stopped
// by the 40 s limit
function ytdlpSearchRun(c, cookieArgs, count, q) {
  const { spawn } = require('child_process');
  return new Promise((resolve) => {
    let out = '';
    let err = '';
    let killed = false;
    let p;
    try {
      p = spawn(c.exe, [...c.args, ...cookieArgs, '--flat-playlist', '-J', '--no-warnings', '--encoding', 'utf-8',
        `ytsearch${count}:${q}`], { windowsHide: true, env: { ...process.env, PYTHONIOENCODING: 'utf-8' } });
    } catch (ex) {
      resolve({ ok: false, error: String(ex.message || ex), killed: true });
      return;
    }
    const t = setTimeout(() => { killed = true; try { p.kill(); } catch { /* nothing */ } }, 40000);
    p.stdout.on('data', (d) => { out += d; });
    p.stderr.on('data', (d) => { err = (err + d).slice(-2000); });
    p.on('error', (ex) => { clearTimeout(t); resolve({ ok: false, error: String(ex.message || ex), killed: true }); });
    p.on('close', () => {
      clearTimeout(t);
      try {
        const j = JSON.parse(out);
        const items = (j.entries || []).filter((e) => e && e.id).map((e) => ({
          src: 'yt',
          id: e.id,
          url: e.url && /^https?:/.test(e.url) ? e.url : `https://www.youtube.com/watch?v=${e.id}`,
          title: e.title || e.id,
          // "Artist - Topic" = the artist's official channel
          artist: String(e.channel || e.uploader || '').replace(/ - Topic$/, ''),
          duration: e.duration || null,
          views: e.view_count || null,
          thumb: `https://i.ytimg.com/vi/${e.id}/mqdefault.jpg`
        }));
        resolve({ ok: true, items });
      } catch {
        resolve({ ok: false, error: (err.trim().split(/\r?\n/).pop() || 'search failed').replace(/^ERROR:\s*/, ''), killed });
      }
    });
  });
}

// --- YOUTUBE / GOOGLE ACCOUNT for yt-dlp ---
// Age-restricted videos ("Sign in to confirm your age") and YouTube's bot
// checks need a signed-in account. Two routes, each used only once the
// user said yes to it (asked the first time, remembered, revocable in ⚙ —
// see yt-set-consent):
//  - the OpenMix window: the user signs in to Google in a window on a
//    temporary in-memory session, emptied when it closes. Only its
//    youtube.com cookies are kept, encrypted: the "jar", in the Netscape
//    format yt-dlp reads. The window is closed right after the sign-in, so
//    YouTube stops rotating those cookies (the method the yt-dlp wiki
//    recommends);
//  - the default browser's session, which yt-dlp reads itself
//    (--cookies-from-browser), for YouTube links only.
// Either one only for a run that needs it: the retry of a video or a
// search YouTube refused without a sign-in. For such a run, the jar is
// decrypted to a temporary file with a random name, deleted when the run
// ends (ytCookiesFor / ytCookiesDone).
const ytJarPath = () => path.join(app.getPath('userData'), 'yt-cookies.bin');
// What OpenMix 0.2 left: the jar in clear (with every Google cookie), and
// the whole Google session in a persistent profile (see ytMigrateLegacy)
const ytLegacyJarPath = () => path.join(app.getPath('userData'), 'yt-cookies.txt');
const ytLegacyPartitionDir = () => path.join(app.getPath('userData'), 'Partitions', 'youtube-login');
// Plain Chrome user agent: Google refuses sign-ins from browsers that
// announce themselves as Electron
const chromeUA = () => `Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/${process.versions.chrome} Safari/537.36`;

// YouTube's own hosts (www., m., music., youtu.be): the only ones a
// YouTube sign-in is ever used for
function isYouTubeUrl(raw) {
  try {
    const u = new URL(String(raw || ''));
    return (u.protocol === 'https:' || u.protocol === 'http:')
      && /(^|\.)(youtube\.com|youtu\.be)$/i.test(u.hostname.replace(/\.$/, ''));
  } catch {
    return false;
  }
}

// The jar's cookie lines: youtube.com only, and only cookies with a value
// (an empty value is a cookie this binary couldn't decrypt: npm start
// shares the data folder with the installed build, whose cookie store is
// encrypted). Signed in = a youtube.com LOGIN_INFO with a value.
function ytJarParse(txt) {
  const lines = [];
  let signedIn = false;
  for (const raw of String(txt || '').split(/\r?\n/)) {
    const line = raw.startsWith('#HttpOnly_') ? raw.slice(10) : raw;
    if (!line || line.startsWith('#')) continue;
    const f = line.split('\t');
    if (f.length !== 7 || !f[6] || !/(^|\.)youtube\.com$/i.test(f[0].replace(/^\./, ''))) continue;
    lines.push(raw);
    if (f[5] === 'LOGIN_INFO') signedIn = true;
  }
  return { lines, signedIn };
}
const ytJarText = (lines) => ['# Netscape HTTP Cookie File', '# Exported by OpenMix for yt-dlp — do not share this file', '', ...lines, ''].join('\n');

let ytReady = Promise.resolve(); // ytMigrateLegacy, started at launch
let ytJarMem = null;             // the jar, when it can't be encrypted (this session only)
let ytJarGen = 0;                // bumped by every sign-in and sign-out (see ytCookiesDone)
let ytJarWrites = Promise.resolve();

// → the jar in clear, or null (none, or unreadable here: another PC or
// Windows account — then shown as a sign-in to redo)
async function ytJarLoad() {
  if (ytJarMem !== null) return ytJarMem;
  let buf;
  try {
    buf = await fsp.readFile(ytJarPath());
  } catch {
    return null;
  }
  if (!secretsAvailable()) return null;
  try {
    return safeStorage.decryptString(buf);
  } catch {
    return null;
  }
}
// One write at a time, through a temporary file: two runs that end
// together never leave half a jar
function ytJarStore(txt) {
  const job = ytJarWrites.then(async () => {
    let enc = null;
    if (secretsAvailable()) {
      try {
        enc = safeStorage.encryptString(txt);
      } catch (err) {
        console.warn('[secrets] encryption failed:', err && err.message);
      }
    }
    if (!enc) {
      ytJarMem = txt; // kept for this session only, never written in clear
      await fsp.rm(ytJarPath(), { force: true });
      return;
    }
    ytJarMem = null;
    const tmp = `${ytJarPath()}.tmp`;
    await fsp.writeFile(tmp, enc);
    try {
      await fsp.rename(tmp, ytJarPath());
    } catch {
      // (a scanner holding the file: written in place)
      await fsp.writeFile(ytJarPath(), enc);
      await fsp.rm(tmp, { force: true }).catch(() => {});
    }
  });
  ytJarWrites = job.catch(() => {});
  return job;
}
function ytJarDelete() {
  const job = ytJarWrites.then(async () => {
    ytJarMem = null;
    await fsp.rm(ytJarPath(), { force: true });
    await fsp.rm(`${ytJarPath()}.tmp`, { force: true });
  });
  ytJarWrites = job.catch(() => {});
  return job;
}

// Plain-text copies of the jar for the runs in progress, one private
// folder each in the temp folder. Its name carries this process's id
// (see ytSweepTemp); the file's name is random. A run that lasts hours (a
// long playlist) keeps its folder's date recent.
const YT_TEMP_MAX_AGE = 6 * 3600e3;
const ytTempDirs = new Map(); // folder → its date-refreshing timer
async function ytTempJar(txt) {
  const dir = await fsp.mkdtemp(path.join(require('os').tmpdir(), `openmix-yt-${process.pid}-`));
  const fresh = setInterval(() => {
    const now = new Date();
    fsp.utimes(dir, now, now).catch(() => {});
  }, YT_TEMP_MAX_AGE / 6);
  fresh.unref?.();
  ytTempDirs.set(dir, fresh);
  const file = path.join(dir, `${require('crypto').randomBytes(16).toString('hex')}.txt`);
  try {
    await fsp.writeFile(file, txt, { encoding: 'utf8', mode: 0o600 });
  } catch (err) {
    await ytTempGone(dir);
    throw err;
  }
  return { dir, file };
}
async function ytTempGone(dir) {
  clearInterval(ytTempDirs.get(dir));
  ytTempDirs.delete(dir);
  await fsp.rm(dir, { recursive: true, force: true }).catch(() => {});
}
// OpenMix closing while a run still goes on: its copy goes too
app.on('will-quit', () => {
  for (const dir of ytTempDirs.keys()) {
    try { require('fs').rmSync(dir, { recursive: true, force: true }); } catch { /* in use */ }
  }
});
// Copies left by an OpenMix that crashed or was killed: its process is
// gone, or its id now belongs to another program (Windows reuses them
// quickly) — then the folder's date gives it away, as no run leaves its
// folder that old. Those of another OpenMix still running are left alone.
async function ytSweepTemp() {
  const base = require('os').tmpdir();
  let names = [];
  try {
    names = await fsp.readdir(base);
  } catch {
    return;
  }
  for (const n of names) {
    const m = /^openmix-yt-(\d+)-/.exec(n);
    if (!m) continue;
    const pid = Number(m[1]);
    const dir = path.join(base, n);
    if (pid !== process.pid && processAlive(pid)) {
      const st = await fsp.stat(dir).catch(() => null);
      if (!st || Date.now() - st.mtimeMs < YT_TEMP_MAX_AGE) continue;
    }
    await fsp.rm(dir, { recursive: true, force: true }).catch(() => {});
  }
}
function processAlive(pid) {
  try {
    process.kill(pid, 0); // signal 0: only tells whether it exists
    return true;
  } catch (err) {
    return !!err && err.code === 'EPERM'; // exists, belongs to someone else
  }
}

// At launch, before any yt-dlp run (they wait for it: ytReady). The jar
// in clear of 0.2 is kept only if it holds a YouTube sign-in — then its
// youtube.com cookies, encrypted — and deleted either way; the 0.2
// persistent Google session (Partitions\youtube-login) is deleted: nothing
// opens it any more. Retried at the next launch if something fails.
async function ytMigrateLegacy() {
  await ytSweepTemp();
  try {
    const jar = ytJarParse(await fsp.readFile(ytLegacyJarPath(), 'utf8'));
    let stored = false;
    try {
      await fsp.access(ytJarPath());
      stored = true;
    } catch { /* no encrypted jar yet */ }
    if (jar.signedIn && !stored) await ytJarStore(ytJarText(jar.lines));
    await fsp.rm(ytLegacyJarPath(), { force: true });
  } catch (err) {
    if (!err || err.code !== 'ENOENT') console.warn('[youtube] old cookie file not converted yet:', err && (err.code || err.message));
  }
  try {
    await fsp.rm(ytLegacyPartitionDir(), { recursive: true, force: true });
  } catch (err) {
    console.warn('[youtube] old sign-in session not deleted yet:', err && err.code);
  }
}

// Cookies for ONE yt-dlp run on `url` (null: a YouTube search), nothing for
// any other site, and only when the run asks: a video or a search goes
// without an account first, and only the retry of one YouTube refused for
// want of a sign-in asks for it. The OpenMix sign-in when asked
// (useAccount: its jar decrypted to a temporary file); else, when asked
// (useBrowser) and allowed in ⚙, the default browser's session.
// → { args, tmp?, gen? }: always handed to ytCookiesDone after the run.
async function ytCookiesFor(url, useBrowser, useAccount) {
  if (url !== null && !isYouTubeUrl(url)) return { args: [] };
  if (!useBrowser && !useAccount) return { args: [] };
  await ytReady;
  const gen = ytJarGen;
  const txt = useAccount ? await ytJarLoad() : null;
  const jar = txt ? ytJarParse(txt) : null;
  if (jar && jar.signedIn) {
    try {
      const tmp = await ytTempJar(ytJarText(jar.lines));
      return { args: ['--cookies', tmp.file], tmp, gen };
    } catch (err) {
      console.warn('[youtube] temporary cookie file not written:', err && err.code);
    }
  }
  if (useBrowser && url !== null && settings.ytBrowserCookies === true) {
    const b = await defaultBrowser();
    if (b) return { args: ['--cookies-from-browser', b.id] };
  }
  return { args: [] };
}
// After the run. yt-dlp writes its cookies back into the --cookies file
// when it ends (YouTube renews some of them): the copy of a run that went
// to its end becomes the stored jar (youtube.com only, still) — unless a
// sign-in or sign-out happened meanwhile. If YouTube ended the session (no
// LOGIN_INFO left), the stored jar shows it: ⚙ asks to sign in again.
// Then the temporary folder goes, whatever happened. Never throws.
async function ytCookiesDone(c, ranToEnd) {
  if (!c || !c.tmp) return;
  try {
    if (ranToEnd && c.gen === ytJarGen) {
      const back = ytJarParse(await fsp.readFile(c.tmp.file, 'utf8'));
      // (checked again right before: no sign-in or sign-out in between)
      if (back.lines.length && c.gen === ytJarGen) await ytJarStore(ytJarText(back.lines));
    }
  } catch { /* the stored jar stays as it was */ } finally {
    await ytTempGone(c.tmp.dir);
  }
}

// DEFAULT BROWSER of the Windows user (fastest route: the YouTube session
// the user already has there, read by yt-dlp's --cookies-from-browser).
// Registry: HKCU\…\UrlAssociations\https\UserChoice → ProgId.
const BROWSER_PROGIDS = [
  [/^ChromeHTML/i, 'chrome', 'Chrome'],
  [/^MSEdge/i, 'edge', 'Edge'],
  [/^Firefox/i, 'firefox', 'Firefox'],
  [/^Brave/i, 'brave', 'Brave'],
  [/^Opera/i, 'opera', 'Opera'],
  [/^Vivaldi/i, 'vivaldi', 'Vivaldi'],
  [/^Chromium/i, 'chromium', 'Chromium']
];
let defaultBrowserCache;
function defaultBrowser() {
  if (defaultBrowserCache !== undefined) return Promise.resolve(defaultBrowserCache);
  return new Promise((resolve) => {
    if (process.platform !== 'win32') { defaultBrowserCache = null; resolve(null); return; }
    require('child_process').execFile('reg', ['query',
      'HKCU\\Software\\Microsoft\\Windows\\Shell\\Associations\\UrlAssociations\\https\\UserChoice', '/v', 'ProgId'],
    { windowsHide: true }, (err, out) => {
      const m = !err && /ProgId\s+REG_SZ\s+(\S+)/i.exec(String(out));
      const hit = m && BROWSER_PROGIDS.find(([re]) => re.test(m[1]));
      defaultBrowserCache = hit ? { id: hit[1], name: hit[2] } : null;
      resolve(defaultBrowserCache);
    });
  });
}

// The sign-in window's youtube.com cookies → the jar (same rules as
// ytJarParse). Not signed in (window closed before the end): nothing is
// kept, and a sign-in already stored stays as it was.
async function ytExportCookies(ses) {
  const lines = [];
  for (const c of await ses.cookies.get({})) {
    if (!c.value || !/(^|\.)youtube\.com$/i.test(String(c.domain || '').replace(/^\./, ''))) continue;
    const sub = !c.hostOnly;
    const dom = sub && !c.domain.startsWith('.') ? `.${c.domain}` : c.domain;
    // a session cookie keeps expiry 0, which yt-dlp reads as a session cookie
    const exp = c.expirationDate ? Math.floor(c.expirationDate) : 0;
    lines.push([dom, sub ? 'TRUE' : 'FALSE', c.path || '/', c.secure ? 'TRUE' : 'FALSE', exp, c.name, c.value].join('\t'));
  }
  const jar = ytJarParse(lines.join('\n'));
  if (!jar.signedIn) return false;
  ytJarGen++;
  await ytJarStore(ytJarText(jar.lines));
  return true;
}

// Sign-in sessions of this launch, emptied as soon as their window closes
const ytLoginSessions = new Set();
function ytForgetSession(ses) {
  ytLoginSessions.delete(ses);
  Promise.allSettled([ses.clearStorageData(), ses.clearCache(), ses.clearAuthCache()]).catch(() => {});
}
function ytLoginWindow() {
  return new Promise((resolve) => {
    // A session of its own, in memory (no "persist:"): Google's session
    // never reaches the disk, and every sign-in starts from a blank page
    const ses = session.fromPartition(`yt-login-${Date.now()}`);
    ytLoginSessions.add(ses);
    denyAllPermissions(ses);
    ses.setUserAgent(chromeUA());
    const lw = new BrowserWindow({
      width: 520,
      height: 720,
      parent: win,
      title: 'YouTube / Google sign-in',
      autoHideMenuBar: true,
      webPreferences: { nodeIntegration: false, contextIsolation: true, session: ses }
    });
    lw.webContents.setUserAgent(chromeUA());
    lw.loadURL(`https://accounts.google.com/ServiceLogin?service=youtube&continue=${encodeURIComponent('https://www.youtube.com/')}`);
    let scheduled = false;
    let finishing = null;
    // (closing the window by hand after signing in counts too)
    const finish = () => finishing || (finishing = (async () => {
      clearInterval(timer);
      let signedIn = false;
      try { signedIn = await ytExportCookies(ses); } catch { /* nothing exported */ }
      resolve(signedIn);
      if (!lw.isDestroyed()) lw.close();
    })());
    // LOGIN_INFO with a value on youtube.com = signed in on YouTube (set
    // once Google redirects back to youtube.com); a short delay lets the
    // other cookies land
    const timer = setInterval(async () => {
      try {
        const c = await ses.cookies.get({ name: 'LOGIN_INFO' });
        if (!scheduled && !finishing && c.some((k) => /youtube\.com$/i.test(k.domain) && k.value)) {
          scheduled = true;
          setTimeout(finish, 2500);
        }
      } catch { /* try again */ }
    }, 800);
    lw.on('closed', async () => {
      await finish();
      ytForgetSession(ses); // only the exported jar remains
    });
  });
}

// What ⚙ shows: signedIn (a jar that works), hasData (something to sign
// out of: a jar, even expired or unreadable here, or what 0.2 left), the
// default browser, and the two answers: browserCookies (true / false /
// null: never asked) and loginConsent (the OpenMix window explained, yes)
async function ytHasData() {
  if (ytJarMem !== null) return true;
  for (const p of [ytJarPath(), ytLegacyJarPath(), ytLegacyPartitionDir()]) {
    try {
      await fsp.access(p);
      return true;
    } catch { /* next */ }
  }
  return false;
}
async function ytAccountInfo() {
  await ytReady;
  const txt = await ytJarLoad();
  return {
    signedIn: !!txt && ytJarParse(txt).signedIn,
    hasData: await ytHasData(),
    browser: await defaultBrowser(),
    browserCookies: typeof settings.ytBrowserCookies === 'boolean' ? settings.ytBrowserCookies : null,
    loginConsent: settings.ytLoginConsent === true
  };
}

// The user's answer in a consent dialog, or the ⚙ switch: 'browser' (true /
// false; anything else: ask again) or 'login' (true; anything else: ask
// again). Enforced here, whatever the page sends next: no browser cookies
// and no sign-in window without a yes.
ipcMain.handle('yt-set-consent', async (_e, route, value) => {
  if (route === 'browser') {
    if (typeof value === 'boolean') settings.ytBrowserCookies = value;
    else delete settings.ytBrowserCookies;
  } else if (route === 'login') {
    if (value === true) settings.ytLoginConsent = true;
    else delete settings.ytLoginConsent;
  } else {
    return null;
  }
  await saveSettings();
  return ytAccountInfo();
});

let ytLoginOpen = null; // the window already open: a second click waits for it
ipcMain.handle('yt-login', async () => {
  if (settings.ytLoginConsent !== true) return { ok: false, error: 'consent' };
  let ok = false;
  try {
    if (!ytLoginOpen) ytLoginOpen = ytLoginWindow().finally(() => { ytLoginOpen = null; });
    ok = await ytLoginOpen;
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
  // Window closed without a sign-in and nothing kept: the yes is asked
  // again next time (⚙ offers Sign out — which takes it back — only when
  // something is kept)
  if (!ok && settings.ytLoginConsent === true && !(await ytHasData())) {
    delete settings.ytLoginConsent;
    await saveSettings();
  }
  return { ok };
});

// Sign out: everything OpenMix holds for YouTube goes — the jar (even
// expired), this launch's sign-in sessions, what 0.2 left — and the yes to
// the sign-in window (asked again next time). The Google account itself
// stays signed in at Google (its security settings end other sessions).
async function ytSignOut() {
  ytJarGen++;
  await ytReady;
  await ytJarDelete().catch((err) => console.warn('[youtube] sign-in not deleted:', err && err.code));
  await fsp.rm(ytLegacyJarPath(), { force: true }).catch(() => {});
  for (const ses of [...ytLoginSessions]) ytForgetSession(ses);
  await fsp.rm(ytLegacyPartitionDir(), { recursive: true, force: true })
    .catch((err) => console.warn('[youtube] old sign-in session not deleted:', err && err.code));
  if ('ytLoginConsent' in settings) {
    delete settings.ytLoginConsent;
    await saveSettings();
  }
}
ipcMain.handle('yt-logout', async () => {
  await ytSignOut();
  return { ok: true };
});

ipcMain.handle('yt-account', () => ytAccountInfo());

// Stops a yt-dlp run (also used by "Delete all my OpenMix data")
function ytdlpKill(p) {
  p._omCancelled = true;
  try {
    if (process.platform === 'win32') {
      // yt-dlp.exe spawns a child process: kill the whole tree
      require('child_process').spawn('taskkill', ['/pid', String(p.pid), '/T', '/F'], { windowsHide: true });
    } else {
      p.kill();
    }
  } catch { /* already finished */ }
}
ipcMain.handle('ytdlp-cancel', async (_e, id) => {
  const p = ytdlpJobs.get(id);
  if (!p) return false;
  ytdlpKill(p);
  return true;
});

// Restart for an update WITHOUT losing the loaded decks: a "restore-once"
// file dropped in the data folder makes the next launch restore the
// session, ONCE (the file is consumed)
ipcMain.handle('take-restore-once', async () => {
  const f = path.join(app.getPath('userData'), 'restore-once');
  try {
    await fsp.access(f);
    await fsp.rm(f, { force: true });
    return true;
  } catch {
    return false;
  }
});

// --- File explorer (classic tree view) ---
ipcMain.handle('fs-roots', async () => {
  const fs = require('fs');
  const roots = [];
  const add = (name, p) => {
    try { if (p && fs.existsSync(p)) roots.push({ name, path: p }); } catch { /* nothing */ }
  };
  // OpenMix's NATIVE folder: always first (the UI gives it its name)
  try {
    await fsp.mkdir(ytdlpOutDir(), { recursive: true });
    roots.push({ name: '📁 OpenMix', path: ytdlpOutDir(), native: true });
  } catch { /* location inaccessible */ }
  add('📁 Music', app.getPath('music'));
  add('📁 Downloads', app.getPath('downloads'));
  add('📁 Desktop', app.getPath('desktop'));
  add('📁 Documents', app.getPath('documents'));
  for (const l of ['C', 'D', 'E', 'F', 'G']) add(`Drive ${l}:`, `${l}:\\`);
  return roots;
});

ipcMain.handle('fs-list', async (_e, dir) => {
  try {
    const entries = await fsp.readdir(dir, { withFileTypes: true });
    return entries
      .filter(e => e.isDirectory() && !e.name.startsWith('.') && !e.name.startsWith('$'))
      .map(e => ({ name: e.name, path: path.join(dir, e.name) }))
      .sort((a, b) => a.name.localeCompare(b.name, 'fr', { sensitivity: 'base' }))
      .slice(0, 500);
  } catch {
    return [];
  }
});

// --- Export a playlist to a USB drive (universal format) ---
// Copied files + M3U8 playlist (readable by CDJs in folder browsing
// and by almost all hardware) + turbomix.json (grids, cues).
// SoundCloud tracks are never exported: they are streamed, and their copy
// in the playback cache is temporary (skippedSc: how many were left out).
ipcMain.handle('export-playlist', async (_e, plName, items) => {
  try {
    const r = await dialog.showOpenDialog(win, {
      title: 'Choose the destination USB drive (or folder)',
      properties: ['openDirectory']
    });
    if (r.canceled || !r.filePaths.length) return { ok: false, canceled: true };
    const root = r.filePaths[0];
    const clean = (s) => String(s).replace(/[<>:"/\\|?*\x00-\x1F]/g, '_').trim().slice(0, 120) || 'untitled';
    const dir = path.join(root, 'TurboMix', clean(plName));
    await fsp.mkdir(dir, { recursive: true });

    const m3u = ['#EXTM3U'];
    const meta = { format: 'turbomix-usb', version: 1, playlist: plName, tracks: [] };
    let n = 0;
    let skipped = 0;
    let skippedSc = 0;
    const data = app.getPath('userData');
    for (const it of Array.isArray(items) ? items : []) {
      if (!it || typeof it !== 'object') continue;
      // (a SoundCloud entry, or a copy from OpenMix's own caches)
      const own = typeof it.path === 'string' && path.isAbsolute(it.path)
        && isInside(data, path.resolve(it.path)) && !insideDlRoot(path.resolve(it.path));
      if (it.sc || own) {
        skippedSc++;
        continue;
      }
      const src = readablePath(it.path);
      if (!src) { skipped++; continue; }
      const ext = path.extname(src) || '.mp3';
      const fname = `${String(n + 1).padStart(2, '0')} - ${clean(it.name)}${ext}`;
      try {
        await fsp.copyFile(src, path.join(dir, fname));
      } catch {
        skipped++;
        continue;
      }
      m3u.push(`#EXTINF:${Math.round(it.duration || 0)},${it.name}`);
      m3u.push(fname);
      meta.tracks.push({
        file: fname,
        name: it.name,
        bpm: it.bpm || null,
        beats: it.beats || null,
        hotCues: it.hotCues || null
      });
      n++;
    }
    await fsp.writeFile(path.join(dir, `${clean(plName)}.m3u8`), m3u.join('\n'), 'utf8');
    await fsp.writeFile(path.join(dir, 'turbomix.json'), JSON.stringify(meta), 'utf8');
    return { ok: true, count: n, skipped, skippedSc, dir };
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

// Save a mix recording ("Save as" dialog)
ipcMain.handle('save-recording', async (_e, data, defaultName) => {
  try {
    const r = await dialog.showSaveDialog(win, {
      title: 'Save the mix',
      defaultPath: path.join(app.getPath('music'), defaultName),
      filters: [{ name: 'Audio WebM (Opus)', extensions: ['webm'] }]
    });
    if (r.canceled || !r.filePath) return { ok: false };
    await fsp.writeFile(r.filePath, Buffer.from(data));
    return { ok: true, path: r.filePath };
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

// ---------------------------------------------------------------------------
// SoundCloud: the site's public v2 API + client_id extracted the way the web player does
// ---------------------------------------------------------------------------

const SC_API = 'https://api-v2.soundcloud.com';
let scClientId = null;

// `acct` is the account OBJECT from settings.scAccounts (not a bare token):
// that is what lets a 401 invalidate THE RIGHT account without touching the others
function scAuthHeaders(acct) {
  return acct && acct.token ? { 'Authorization': `OAuth ${acct.token}` } : {};
}

// Identity probe: the ONLY verdict allowed to clear a token.
// /me answers 200 with a valid OAuth EVEN WITHOUT a client_id — so an
// expired client_id can no longer make a live session look dead.
// Memoized for 30 s: a playlist failing in a loop must not trigger
// one probe per track.
let scProbe = { at: 0, key: null, dead: false, pending: null };
async function scTokenReallyDead(acct) {
  const key = acct.token;
  if (scProbe.key === key && !scProbe.pending && Date.now() - scProbe.at < 30000) return scProbe.dead;
  if (scProbe.pending && scProbe.key === key) return scProbe.pending;
  scProbe = { at: 0, key, dead: false, pending: null };
  scProbe.pending = (async () => {
    let dead = false;
    try {
      const r = await fetch(`${SC_API}/me`, {
        headers: { 'Accept': 'application/json', 'Authorization': `OAuth ${key}` }
      });
      dead = r.status === 401; // 403 / 404 / 429 / 5xx: conclude NOTHING
    } catch {
      dead = false;            // network down: above all, don't log out
    }
    scProbe = { at: Date.now(), key, dead, pending: null };
    return dead;
  })();
  return scProbe.pending;
}

async function scGetJson(url, acct = null, opts = {}) {
  const get = () => fetch(url, { headers: { 'Accept': 'application/json', ...scAuthHeaders(acct) } });
  let r = await get();
  // 429 = too many requests (SoundCloud rate-limits): wait and retry
  // instead of showing the user a loading error
  for (let i = 0; i < 2 && r.status === 429; i++) {
    await new Promise((ok) => setTimeout(ok, 1200 * (i + 1)));
    r = await get();
  }
  // opts.keepToken: a 401 from A STREAM's URL proves NOTHING about the
  // session (most often track_authorization is missing) — invalidating the
  // token on that logged out a perfectly valid paid account, and made
  // every following track fail in cascade.
  if (r.status === 401 && acct && acct.token && !opts.keepToken) {
    // A 401 does NOT PROVE the session is dead: it may be the expired
    // public client_id, a track without rights, a malformed URL.
    // We log out ONLY if the /me probe confirms it — otherwise valid paid
    // accounts got kicked out, PERSISTENTLY (the null goes back into the
    // settings), and the rest of the night failed.
    if (await scTokenReallyDead(acct)) {
      // TARGETED invalidation: only THIS account is marked expired (the entry
      // stays in the list to offer reconnection) — in b2b, the buddy's
      // dead token must not log everyone out.
      acct.token = null;
      await saveSettings();
      throw new Error(`SoundCloud session for ${acct.name || 'your account'} expired — reconnect this account`);
    }
    // Live session: it's most likely the client_id. Let
    // "SoundCloud HTTP 401" bubble up so scTry re-extracts a fresh one.
    throw new Error('SoundCloud HTTP 401');
  }
  if (!r.ok) throw new Error(`SoundCloud HTTP ${r.status}`);
  return r.json();
}

// Gets a client_id: environment variable, saved settings, otherwise
// automatic discovery in the SoundCloud website's scripts.
// One discovery at a time: parallel 401s (several guests searching at
// once) share it instead of each re-reading soundcloud.com.
let scClientIdScrape = null;
async function scEnsureClientId(force = false) {
  if (!force) {
    if (scClientId) return scClientId;
    if (process.env.SOUNDCLOUD_CLIENT_ID) {
      scClientId = process.env.SOUNDCLOUD_CLIENT_ID;
      return scClientId;
    }
    if (settings.scClientId) {
      scClientId = settings.scClientId;
      return scClientId;
    }
  }
  if (!scClientIdScrape) {
    scClientIdScrape = scScrapeClientId().finally(() => { scClientIdScrape = null; });
  }
  return scClientIdScrape;
}
async function scScrapeClientId() {
  const html = await (await fetch('https://soundcloud.com')).text();
  const scripts = [...html.matchAll(/<script[^>]+src="([^"]+sndcdn\.com[^"]+\.js)"/g)].map(m => m[1]);
  for (const u of scripts.reverse()) {
    try {
      const js = await (await fetch(u)).text();
      const m = js.match(/client_id\s*[:=]\s*"([a-zA-Z0-9]{20,})"/);
      if (m) {
        scClientId = m[1];
        settings.scClientId = scClientId;
        await saveSettings();
        return scClientId;
      }
    } catch { /* next script */ }
  }
  throw new Error('SoundCloud client_id not found');
}

// Retries once with a fresh client_id if SoundCloud returns 401/403
async function scTry(fn) {
  try {
    return await fn();
  } catch (e) {
    // ANCHORED on "SoundCloud HTTP": only API calls justify re-extracting
    // the client_id. A "Segment HTTP 403" (expiring signed CDN URL)
    // restarted the whole track download — while a new client_id
    // obviously doesn't re-sign a CDN URL.
    if (/SoundCloud HTTP (401|403)/.test(String(e))) {
      await scEnsureClientId(true);
      return fn();
    }
    throw e;
  }
}

// Adopts the token from the HISTORICAL browser session (pre-multi-account
// login, cookie in the default session). ONE-SHOT: the scCookieMigrated
// flag guarantees this cookie is NEVER read again — otherwise deleting
// the historical account would resurrect it at the next sc-status.
async function scAdoptCookieToken() {
  if (settings.scCookieMigrated) return;
  settings.scCookieMigrated = true; // even on failure: a single attempt
  try {
    const cookies = await session.defaultSession.cookies.get({ name: 'oauth_token' });
    const c = cookies.find(k => k.domain.includes('soundcloud.com') && k.value);
    // fromCookie: when this account is removed we'll know the cookie must
    // ALSO be removed from the default session
    if (c) scNewAccount(null, c.value, { fromCookie: true });
  } catch { /* no cookie */ }
  await saveSettings();
}

// ONE-TIME CLEANUP of the window's own browser session. OpenMix 0.1.0
// signed in to SoundCloud there: the SoundCloud session cookies, the ad
// and tracking cookies of the sign-in page, its site storage and the HTTP
// cache stayed on disk. The app page needs none of it (a local file; the
// requests are made by the main process). The SoundCloud account is
// adopted first, then all cookies, the cache and those sites' storage are
// cleared. The app's own Local Storage (session, MIDI maps, playlist sort,
// settings…) belongs to the file:// page and is never touched. Retried at
// the next launch until it succeeds.
const LEGACY_ORIGINS = [
  'https://soundcloud.com', 'https://secure.soundcloud.com', 'https://api-auth.soundcloud.com',
  'https://m.soundcloud.com', 'https://accounts.google.com', 'https://www.facebook.com',
  'https://appleid.apple.com'
];
async function purgeLegacySession() {
  if (settings.legacySessionPurged) return;
  try {
    await scAdoptCookieToken();
    const ses = session.defaultSession;
    await ses.clearData({ dataTypes: ['cookies'] });
    await ses.clearData({
      dataTypes: ['localStorage', 'indexedDB', 'serviceWorkers', 'fileSystems'],
      origins: LEGACY_ORIGINS
    });
    await ses.clearCache();
    await ses.cookies.flushStore();
    settings.legacySessionPurged = true;
    await saveSettings();
  } catch (err) {
    console.error('[startup] old browser data not cleared yet:', err && err.message);
  }
}

// Official SoundCloud login window; the session token (oauth_token
// cookie) is retrieved once the user is logged in. Only that token is
// kept: the window's session is emptied as soon as it closes.
function scLoginWindow() {
  return new Promise((resolve) => {
    // EPHEMERAL partition (no "persist:" prefix = in-memory session):
    // every login starts from a BLANK page.
    // Without it, the 2nd account landed on the 1st one's logged-in session
    // (impossible to add the buddy's account without logging out your own).
    const ses = session.fromPartition(`sc-login-${Date.now()}`);
    denyAllPermissions(ses);
    const lw = new BrowserWindow({
      width: 540,
      height: 760,
      parent: win,
      title: 'SoundCloud login',
      autoHideMenuBar: true,
      webPreferences: {
        nodeIntegration: false,
        contextIsolation: true,
        session: ses
      }
    });
    lw.loadURL('https://soundcloud.com/signin');
    let done = false;
    const timer = setInterval(async () => {
      try {
        const cookies = await lw.webContents.session.cookies.get({ name: 'oauth_token' });
        const c = cookies.find(k => k.domain.includes('soundcloud.com') && k.value);
        if (c && !done) {
          done = true;
          clearInterval(timer);
          resolve(c.value);
          lw.close();
        }
      } catch { /* try again */ }
    }, 700);
    lw.on('closed', () => {
      clearInterval(timer);
      if (!done) resolve(null);
      // the sign-in page's cookies (that session included) and its cache
      // stay in memory until OpenMix closes otherwise
      Promise.allSettled([ses.clearStorageData(), ses.clearCache(), ses.clearAuthCache()]).catch(() => {});
    });
  });
}

// Account login: the SAME handler serves the 1st login, adding the
// buddy's account (b2b) and reconnecting an expired account. No more
// "already connected" short-circuit: every call opens a blank window.
ipcMain.handle('sc-login', async () => {
  try {
    const accounts = scAccounts();
    const token = await scLoginWindow();
    if (!token) return { ok: false, error: 'Login canceled' };
    let cid = '';
    try { cid = await scEnsureClientId(); } catch { /* the token may be enough */ }
    const q = cid ? `?client_id=${cid}` : '';
    // /me with THIS token: identifies the account (display name + duplicate check).
    // Throwaway account object: a 401 here must not invalidate anyone else.
    const me = await scGetJson(`${SC_API}/me${q}`, { name: null, token });
    const name = me.username || null;
    // A migrated account (name still null) must be identified BEFORE the
    // duplicate check, otherwise reconnecting to your own account would duplicate it
    for (const a of accounts) {
      if (!a.name && a.token) {
        try {
          const m = await scGetJson(`${SC_API}/me${q}`, a);
          a.name = m.username || null;
        } catch { /* dead token: already invalidated by scGetJson */ }
      }
    }
    // IN-PLACE reconnection: same account already known → REUSE its entry
    // (same id, same index): the rows already displayed stay valid
    const existing = accounts.findIndex(a => name && a.name === name);
    let acct;
    if (existing >= 0) {
      if (accounts[existing].token) {
        await saveSettings(); // freshly learned names are worth keeping
        return { ok: false, error: `Account ${name} already connected` };
      }
      acct = accounts[existing];
      acct.token = token;
    } else {
      acct = scNewAccount(name, token);
    }
    await saveSettings();
    // askOwner: the page asks whether this account is the DJ's own
    // (sc-set-owner) — when no account is any more (theirs was removed),
    // and when a new one joins another that is (the first one connected
    // on this PC may well be a friend's). ownerName: that other one's name
    // ('' if unknown), null when there is none.
    const owner = accounts.find((a) => a.owner);
    return {
      ok: true, name, index: accounts.indexOf(acct), id: acct.id,
      askOwner: !owner || (existing < 0 && owner !== acct),
      ownerName: owner && owner !== acct ? owner.name || '' : null
    };
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

// Removes an account from this PC (right-click on its 👤 row in the UI;
// ref: its position in the list, or its id): its entry and token, its
// downloads in progress, its traces in the SoundCloud cache
// (scCacheForgetAccount) and, for the account adopted from the 0.1 browser
// session, that cookie. Its session stays valid at SoundCloud until it
// expires (the page says so).
ipcMain.handle('sc-remove-account', async (_e, ref) => {
  try {
    const accounts = scAccounts();
    const acct = scAcctByRef(ref);
    if (!acct) return { ok: false, error: 'Unknown account' };
    accounts.splice(accounts.indexOf(acct), 1);
    // every load of its own, two of the same track included: a copy
    // arriving now is not kept (scCacheStore)
    for (const ac of scLoads) if (ac.acct === acct) ac.abort();
    acct.token = null; // a request still running goes on without it
    scSealed.delete(acct);
    // Account inherited from the historical browser session: ALSO remove the
    // cookie from the default session, otherwise the token would linger on disk
    if (acct.fromCookie) {
      try {
        await session.defaultSession.cookies.remove('https://soundcloud.com', 'oauth_token');
      } catch { /* already gone */ }
    }
    await saveSettings();
    scCacheTask(() => scCacheForgetAccount(acct));
    return { ok: true, accounts: scAccountList() };
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

// "This is my account" (the question after a sign-in while no account is
// the owner, or an account row's right-click menu): that account becomes
// the DJ's own, used for whatever names no account (see scAcctFor), and
// no other one is
ipcMain.handle('sc-set-owner', async (_e, ref) => {
  const acct = scAcctByRef(ref);
  if (!acct) return { ok: false, error: 'Unknown account' };
  for (const a of scAccounts()) {
    if (a === acct) a.owner = true;
    else delete a.owner;
  }
  await saveSettings();
  return { ok: true, accounts: scAccountList() };
});

ipcMain.handle('sc-status', async () => {
  await scAdoptCookieToken();
  const accounts = scAccounts();
  return {
    connected: accounts.some(a => a.token),
    accounts: scAccountList()
  };
});

// Playlists OF THE REQUESTED ACCOUNT (its position or id): the user's own +
// those in their library. Nothing named → account 0, as before multi-account.
ipcMain.handle('sc-my-playlists', async (_e, accountRef) => {
  try {
    await scAdoptCookieToken();
    const acct = scAcctByRef(accountRef ?? 0);
    const idx = scAccounts().indexOf(acct);
    if (!acct || !acct.token) return { ok: false, needLogin: true, error: 'Not connected to SoundCloud' };
    return await scTry(async () => {
      let cid = '';
      try { cid = await scEnsureClientId(); } catch { /* the token may be enough */ }
      const q = cid ? `client_id=${cid}&` : '';
      const me = await scGetJson(`${SC_API}/me?${q}`.replace(/[?&]$/, ''), acct);
      // Account migrated from the old single-account setting: learn its name here
      if (!acct.name && me.username) {
        acct.name = me.username;
        await saveSettings();
      }
      const seen = new Set();
      const items = [];
      const push = (p) => {
        if (p && p.permalink_url && !seen.has(p.permalink_url)) {
          seen.add(p.permalink_url);
          items.push({
            scPlaylist: true,
            permalink: p.permalink_url,
            name: p.title,
            trackCount: p.track_count
          });
        }
      };
      try {
        const lib = await scGetJson(`${SC_API}/me/library/all?${q}limit=100`, acct);
        for (const it of (lib.collection || [])) push(it.playlist);
      } catch { /* endpoint sometimes unavailable */ }
      try {
        const own = await scGetJson(`${SC_API}/users/${me.id}/playlists?${q}limit=100`, acct);
        for (const p of (own.collection || [])) push(p);
      } catch { /* same */ }
      // LIKES first, like a playlist — "a likes playlist" (David)
      items.unshift({ scLikes: true, name: '❤ Likes', trackCount: null });
      return { ok: true, username: me.username, accountIdx: idx, accountId: acct.id, playlists: items };
    });
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

// All LIKED tracks of the requested account (paginated) — nothing named: account 0
ipcMain.handle('sc-my-likes', async (_e, accountRef) => {
  try {
    await scAdoptCookieToken();
    const acct = scAcctByRef(accountRef ?? 0);
    const idx = scAccounts().indexOf(acct);
    if (!acct || !acct.token) return { ok: false, needLogin: true, error: 'Not connected to SoundCloud' };
    return await scTry(async () => {
      let cid = '';
      try { cid = await scEnsureClientId(); } catch { /* the token may be enough */ }
      const q = cid ? `client_id=${cid}&` : '';
      const me = await scGetJson(`${SC_API}/me?${q}`.replace(/[?&]$/, ''), acct);
      if (!acct.name && me.username) {
        acct.name = me.username;
        await saveSettings();
      }
      const raw = [];
      let url = `${SC_API}/users/${me.id}/track_likes?${q}limit=100&linked_partitioning=1`;
      for (let page = 0; page < 10 && url; page++) {
        const r = await scGetJson(url, acct);
        for (const it of (r.collection || [])) {
          // Only the like wrapper's creation date is the date of the like.
          // A bare track's created_at is its upload date.
          const t = it.track ? { ...it.track, added_at: it.created_at ?? it.added_at } : it;
          if (t && t.id) raw.push(t);
        }
        url = r.next_href
          ? r.next_href + (cid && !r.next_href.includes('client_id') ? `&client_id=${cid}` : '')
          : null;
      }
      const tracks = await scHydrateTracks(raw, cid, acct);
      return { ok: true, username: me.username, accountIdx: idx, accountId: acct.id, tracks };
    });
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

// An "encrypted-hls" stream is DRM-protected (FairPlay/Widevine): its key
// is only delivered to the site's player. We can neither play nor analyze it —
// we must SAY so, not show "loading error".
const scIsDrm = (c) => /encrypted/i.test((c.format && c.format.protocol) || '');

function scSimplifyTrack(t) {
  const codings = (t.media && t.media.transcodings) || [];
  const drm = codings.length > 0 && codings.every(scIsDrm);
  return {
    drm,
    scId: t.id,
    name: `${(t.user && t.user.username) || '?'} - ${t.title || t.id}`,
    duration: t.duration ? t.duration / 1000 : null,
    // Real length: without a Go+ session a SNIP track reports its 30 s
    // preview in duration
    fullDuration: t.full_duration ? t.full_duration / 1000 : null,
    // Credit: the uploader and their SoundCloud page
    artist: (t.user && t.user.username) || null,
    artistUrl: (t.user && t.user.permalink_url) || null,
    // TRACK LINK — without it, crowd requests coming from the SoundCloud
    // search arrived without an address and were ALL rejected
    permalink: t.permalink_url || null,
    // Rights: show them instead of making the row disappear
    policy: t.policy || null,             // ALLOW / MONETIZE / SNIP / BLOCK
    snipped: t.snipped === true || codings.some((c) => c.snipped === true),
    blocked: t.policy === 'BLOCK',
    streamable: t.streamable !== false && t.policy !== 'BLOCK',
    // SoundCloud artwork (t500 = large size) — cover art on the deck
    artwork: t.artwork_url ? t.artwork_url.replace('-large', '-t500x500') : null,
    // Waveform published by SoundCloud: the preview in the list WITHOUT
    // downloading the audio
    waveform: t.waveform_url || null
  };
}

// SoundCloud waveform (wave.sndcdn.com): the .json version gives
// ~1800 heights 0-140. Reduced to 600 points for the list preview.
ipcMain.handle('sc-waveform', async (_e, url) => {
  try {
    if (!/^https:\/\/([a-z0-9-]+\.)*sndcdn\.com\//i.test(String(url || ''))) return { ok: false };
    const r = await fetch(String(url).replace(/\.png(\?.*)?$/i, '.json'));
    if (!r.ok) return { ok: false };
    const j = await r.json();
    const src = Array.isArray(j.samples) ? j.samples : [];
    if (!src.length) return { ok: false };
    const n = Math.min(600, src.length);
    const out = new Array(n);
    for (let i = 0; i < n; i++) {
      const a = Math.floor((i / n) * src.length);
      const b = Math.max(a + 1, Math.floor(((i + 1) / n) * src.length));
      let m = 0;
      for (let k = a; k < b; k++) if (src[k] > m) m = src[k];
      out[i] = m;
    }
    return { ok: true, samples: out };
  } catch {
    return { ok: false };
  }
});

// Fills in "stub" tracks (playlists only return the first ones in full).
// The account is passed along: without it, a playlist's private/Go+
// tracks would remain invisible stubs.
async function scHydrateTracks(tracks, cid, acct = null) {
  const stubs = tracks.filter(t => !t.title).map(t => t.id);
  const byId = new Map();
  for (let i = 0; i < stubs.length; i += 30) {
    const ids = stubs.slice(i, i + 30).join(',');
    try {
      const full = await scGetJson(`${SC_API}/tracks?ids=${ids}&client_id=${cid}`, acct);
      for (const t of full) byId.set(t.id, t);
    } catch { /* unavailable tracks: ignored */ }
  }
  const rows = [];
  for (const entry of tracks) {
    const track = entry.title ? entry : byId.get(entry.id);
    if (!track) continue;
    const row = scSimplifyTrack(track);
    // Keep an explicit membership date from the original entry, even
    // when the track metadata came from a separate request.
    const addedAt = entry.added_at && Date.parse(entry.added_at);
    if (Number.isFinite(addedAt)) row.addedAt = addedAt;
    rows.push(row);
  }
  return rows;
}

// Resolves a SoundCloud URL: playlist -> tracks; profile -> list of playlists.
// accountRef = account whose token goes with the requests (private / Go+
// playlists), see scAcctFor. accountId in the answer: the account the
// rows belong to (null: none named).
ipcMain.handle('sc-resolve', async (_e, url, accountRef) => {
  try {
    if (!/^https?:\/\/(www\.|m\.|on\.)?soundcloud\.com\//.test(url.trim())) {
      return { ok: false, error: 'This is not a soundcloud.com link' };
    }
    const named = scAcctByRef(accountRef);
    const accountId = named ? named.id : null;
    const acct = scAcctFor(accountRef);
    return await scTry(async () => {
    const cid = await scEnsureClientId();
    const obj = await scGetJson(`${SC_API}/resolve?url=${encodeURIComponent(url.trim())}&client_id=${cid}`, acct);

    if (obj.kind === 'playlist') {
      const tracks = await scHydrateTracks(obj.tracks || [], cid, acct);
      return { ok: true, kind: 'playlist', title: obj.title, accountId, tracks };
    }
    if (obj.kind === 'user') {
      const pl = await scGetJson(`${SC_API}/users/${obj.id}/playlists?client_id=${cid}&limit=50`, acct);
      const items = (pl.collection || []).map(p => ({
        scPlaylist: true,
        permalink: p.permalink_url,
        name: p.title,
        trackCount: p.track_count
      }));
      return { ok: true, kind: 'user', title: obj.username, accountId, playlists: items };
    }
    if (obj.kind === 'track') {
      return { ok: true, kind: 'playlist', title: obj.title, accountId, tracks: [scSimplifyTrack(obj)] };
    }
    return { ok: false, error: `Unsupported link type: ${obj.kind}` };
    });
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

// Search the WHOLE SoundCloud catalog (not just playlists).
// Shared function: used by the app (IPC) AND by the guest page
// (/scsearch) — guests search from their phone.
// opts.anonymous (guests): never the DJ's or a friend's account, only the
// public client_id, like a logged-out visitor — and no fallback to a token.
async function scSearchTracks(query, accountRef, opts = {}) {
  try {
    const q = String(query || '').trim();
    if (!q) return { ok: false, error: 'Empty search' };
    const named = opts.anonymous ? null : scAcctByRef(accountRef);
    const acct = opts.anonymous ? null : scAcctFor(accountRef);
    return await scTry(async () => {
      const cid = await scEnsureClientId();
      const res = await scGetJson(
        `${SC_API}/search/tracks?q=${encodeURIComponent(q)}&client_id=${cid}&limit=50`, acct);
      const tracks = (res.collection || [])
        .filter(t => t && t.id && (t.kind === 'track' || !t.kind))
        .map(scSimplifyTrack)
        // "streamable" is a LEGACY field from the old API: it is false on
        // tracks that play just fine once authenticated — it SILENTLY
        // dropped results. Now only actual takedowns (BLOCK) are hidden,
        // which no subscription unlocks.
        .filter(t => !t.blocked);
      return { ok: true, tracks, accountId: named ? named.id : null };
    });
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
}
ipcMain.handle('sc-search', (_e, query, accountRef) => scSearchTracks(query, accountRef));

// Opens a link in the system BROWSER (clickable guest page)
ipcMain.handle('open-external', (_e, url) => openWebLink(url));

// Downloads a SoundCloud track's audio stream for the playback cache (the
// only place SoundCloud audio is ever written: no permanent copies, see
// scCacheMaintain). The account (acct) opens access to private/Go+ tracks; the raw stream
// fetches further down stay unauthenticated: they are already-signed URLs.
// IN-PROGRESS SoundCloud downloads (scId → AbortController): loading
// another track on the deck CANCELS the first (a 3 h set started by mistake).
// scLoads holds every one of them, two loads of the same track included:
// removing an account stops each of its own (sc-remove-account).
const scAborts = new Map();
const scLoads = new Set();
ipcMain.handle('sc-cancel', async (_e, scId) => {
  const ac = scAborts.get(String(scId));
  if (ac) ac.abort();
  return !!ac;
});

async function scDownloadToFile(scId, store, acct = null, signal = null) {
    // Through the account or not: decided now, once for the whole download
    // (the copy is classified by it below). A token found dead meanwhile
    // makes the next requests anonymous — the copy still counts as that
    // account's; a token arriving meanwhile is never used.
    const viaAccount = !!(acct && acct.token);
    if (!viaAccount) acct = null;
    const cid = await scEnsureClientId();
    const arr = await scGetJson(`${SC_API}/tracks?ids=${scId}&client_id=${cid}`, acct);
    const track = arr && arr[0];
    if (!track) throw new Error('Track not found');

    const allCodings = (track.media && track.media.transcodings) || [];
    if (!allCodings.length) {
      throw new Error(track.policy === 'BLOCK'
        ? 'Track blocked in your country'
        : 'This track has no available stream (removed, private, or deleted)');
    }
    // DRM-protected streams are DISCARDED: their key is reserved for the
    // site's player (FairPlay/Widevine). Downloading them would only give
    // encrypted bytes — a fake "success" with an unreadable file.
    const codings = allCodings.filter((c) => !scIsDrm(c));
    if (!codings.length) {
      // Encrypted stream: the key is only delivered to the site's player.
      // Nothing to "fix" in code, and nothing to bypass — we say so, that's all.
      throw new Error('Protected track (DRM): playback outside the service’s site isn’t allowed. Use a file you own, or another track.');
    }

    // Stream PREFERENCE ORDER — nothing is rejected up front anymore:
    // many tracks (Go+ ones included) only expose AAC or Opus, and the
    // old "mpeg|mp3" filter declared them unplayable.
    const score = (c) => {
      const p = (c.format && c.format.protocol) || '';
      const m = (c.format && c.format.mime_type) || '';
      if (p === 'progressive' && /mpeg/.test(m)) return 0; // direct mp3: ideal
      if (p === 'progressive') return 1;
      if (p === 'hls' && /mpeg/.test(m)) return 2;
      if (p === 'hls' && /(mp4|aac)/.test(m)) return 3;    // AAC: Chromium can play it
      return 4;                                            // opus & co: last resort
    };
    const ordered = [...codings].sort((a, b) => score(a) - score(b));
    // track_authorization: PER-TRACK token returned with the track — without
    // it the API answers 401/403 on most tracks. It was THE cause of the
    // repeated "loading errors", paid account included.
    const ta = track.track_authorization
      ? `&track_authorization=${encodeURIComponent(track.track_authorization)}`
      : '';

    const getBin = async (u, what) => {
      if (signal && signal.aborted) throw new Error('Loading cancelled');
      let r = await fetch(u, { signal });
      for (let i = 0; i < 2 && (r.status === 429 || r.status >= 500); i++) {
        await new Promise((ok) => setTimeout(ok, 900 * (i + 1)));
        r = await fetch(u, { signal });
      }
      if (!r.ok) throw new Error(`${what} HTTP ${r.status}`);
      return Buffer.from(await r.arrayBuffer());
    };

    // TRY EACH STREAM in order: a broken transcoding no longer dooms the
    // track as long as another one remains
    let lastErr = null;
    for (const chosen of ordered) {
      try {
        const sep = chosen.url.includes('?') ? '&' : '?';
        const { url: streamUrl } = await scGetJson(
          `${chosen.url}${sep}client_id=${cid}${ta}`, acct, { keepToken: true });
        let buf;
        if ((chosen.format && chosen.format.protocol) === 'progressive') {
          buf = await getBin(streamUrl, 'Stream');
        } else {
          const m3u8 = await (await fetch(streamUrl, { signal })).text();
          const lines = m3u8.split('\n').map(l => l.trim()).filter(Boolean);
          const segs = lines.filter(l => !l.startsWith('#'));
          if (!segs.length) throw new Error('Empty stream playlist');
          const parts = [];
          // fMP4 (HLS AAC) : les segments média sont ILLISIBLES sans le
          // segment d'init (EXT-X-MAP) — sans lui le fichier concaténé ne
          // se décodait pas (« loading error » à chaque chargement)
          const mapLine = lines.find(l => l.startsWith('#EXT-X-MAP:'));
          const initUri = mapLine && (/URI="([^"]+)"/.exec(mapLine) || [])[1];
          if (initUri) parts.push(await getBin(new URL(initUri, streamUrl).href, 'Init'));
          for (const seg of segs) parts.push(await getBin(new URL(seg, streamUrl).href, 'Segment'));
          buf = Buffer.concat(parts);
        }
        if (!buf || buf.length < 2048) throw new Error('Empty stream');
        // "Preview" track: SoundCloud only serves 30 s when the account
        // lacks the rights. We FLAG it and record it in the cache —
        // otherwise the preview was replayed forever, even after
        // connecting the subscribed account.
        // sub / priv: a subscription-only (Go+) track in full, or a private
        // track, that came through THIS account: the cache keeps it for
        // that account only (see scCacheUsable)
        const info = {
          full: !track.snipped,
          sub: viaAccount && !track.snipped
            && (track.monetization_model === 'SUB_HIGH_TIER' || track.policy === 'SNIP'),
          priv: viaAccount && track.sharing === 'private',
          warning: track.snipped
            ? '30s preview: connect the subscribed SoundCloud account for the full track'
            : null
        };
        // Cancelled meanwhile: nothing is written
        if (signal && signal.aborted) throw new Error('Loading cancelled');
        // store: a function (info, buf) that stores the complete copy in
        // the playback cache and returns its path (see sc-fetch-track)
        const out = await store(info, buf);
        return { dest: out, bytes: buf.length, ...info };
      } catch (e) {
        // cancelled: definitely don't try the next stream
        if (signal && signal.aborted) throw new Error('Loading cancelled');
        lastErr = e;
      }
    }
    throw new Error(track.snipped
      ? 'Track reserved for subscribers (Go+) — connect the subscribed account in ⚙'
      : `No playable stream: ${lastErr ? lastErr.message : 'unknown'}`);
}

// Identity of the account that filled a cache entry: its random id, never
// its name ('anonyme': no account). If the subscribed account is finally
// connected, a cached 30 s preview MUST be re-downloaded instead of being
// replayed forever.
function scAcctKey(acct) {
  return acct && acct.token ? `id:${acct.id}` : 'anonyme';
}
// The account a request is made for, even while its token has expired
// (then the request itself is anonymous, see scAcctFor): the one named,
// else — none named, or removed since — the PC owner's. Its own complete
// copies stay playable. null: no such account.
function scAcctOwnKey(ref) {
  const a = scAcctByRef(ref) || scAccounts().find((x) => x.owner);
  return a ? `id:${a.id}` : null;
}
// Whether a cache entry may serve a request made with `key`: a complete
// track, unless only the account that fetched it may hear it (Go+ in full,
// private: never handed to another account); a preview, for the account
// that fetched it only (any other may get the whole track)
function scCacheUsable(m, key) {
  if (!m) return false;
  if (m.full === true) return !(m.sub || m.priv) || m.acct === key;
  return m.acct === key;
}

// A track's copies in the cache: <scId>.mp3 + <scId>.json, the copy every
// account shares. When that one is a copy only its own account may hear
// (Go+ in full, private) and another account loads the track, that other
// account gets a pair of its own next to it, <scId>.<tag>.mp3 + .json
// (tag: from the account's key, see scAcctKey): neither copy ever replaces
// the other.
const scCacheDir = () => path.join(app.getPath('userData'), 'sc-cache');
const scCacheTag = (key) => require('crypto').createHash('sha256').update(String(key)).digest('hex').slice(0, 12);
function scCacheFiles(id, key = null) {
  const base = key ? `${id}.${scCacheTag(key)}` : String(id);
  return { mp3: path.join(scCacheDir(), `${base}.mp3`), meta: path.join(scCacheDir(), `${base}.json`) };
}
// → a copy's metadata, or null (no copy, an empty file, no metadata)
async function scCacheRead(files) {
  try {
    const st = await fsp.stat(files.mp3);
    const m = JSON.parse(await fsp.readFile(files.meta, 'utf8'));
    if (!(st.size > 0 && m && typeof m === 'object')) return null;
    // Copies downloaded by a version that skipped the fMP4 init segment
    // (HLS AAC) are undecodable forever: they start with "styp" instead of
    // "ftyp". Drop them — the track re-downloads whole at the next load.
    const fh = await fsp.open(files.mp3, 'r');
    try {
      const head = Buffer.alloc(8);
      await fh.read(head, 0, 8, 0);
      if (head.toString('latin1', 4, 8) === 'styp') {
        fsp.rm(files.mp3, { force: true }).catch(() => {});
        fsp.rm(files.meta, { force: true }).catch(() => {});
        return null;
      }
    } finally {
      await fh.close();
    }
    return m;
  } catch {
    return null;
  }
}
// The copy a request may play — the shared one, else that account's own
// pair; a complete copy before a preview — or null. key: who the request
// fetches as (scAcctKey), own: the account it is made for (scAcctOwnKey).
async function scCacheFind(id, key, own) {
  const found = [scCacheFiles(id), scCacheFiles(id, key)];
  if (own && own !== key) found.push(scCacheFiles(id, own));
  let preview = null;
  for (const files of found) {
    const m = await scCacheRead(files);
    if (!m) continue;
    if (m.full === true && (scCacheUsable(m, key) || (own && m.acct === own))) return { files, m };
    if (!preview && m.full !== true && scCacheUsable(m, key)) preview = { files, m };
  }
  return preview;
}

// One change at a time to a track's copies (all of them: the shared one
// and the pairs): storing a copy that just arrived (sc-fetch-track) or a
// cleanup rewriting it (scCacheRewrite). id: the track's SoundCloud id.
const scCacheLocks = new Map(); // id → the end of its queue (never rejects)
function scCacheLock(id, fn) {
  const run = (scCacheLocks.get(id) || Promise.resolve()).then(fn);
  const tail = run.then(() => {}, () => {});
  scCacheLocks.set(id, tail);
  tail.then(() => {
    if (scCacheLocks.get(id) === tail) scCacheLocks.delete(id);
  });
  return run;
}

// Jobs that rewrite the cache's metadata files (a removed account's
// traces, the names older versions wrote): one at a time, and track
// fetches wait for them — at most 10 s (scCacheIdle)
let scCacheJobs = Promise.resolve();
function scCacheTask(fn) {
  scCacheJobs = scCacheJobs.then(fn).catch((err) => console.warn('[soundcloud] cache cleanup:', err && err.message));
  return scCacheJobs;
}
const scCacheIdle = () => Promise.race([scCacheJobs, new Promise((resolve) => setTimeout(resolve, 10000))]);
// Every metadata file of the cache, accounts' own pairs included:
// fn(meta, { pair }) answers 'keep', 'drop' (the track goes with it) or
// the metadata to write instead. A metadata file is never deleted on its
// own: that would only force a download again. Each one under its
// track's lock: never in the middle of a copy being stored.
async function scCacheRewrite(fn) {
  const dir = scCacheDir();
  let names = [];
  try {
    names = await fsp.readdir(dir);
  } catch {
    return;
  }
  for (const n of names) {
    const id = /^((\d+)(\.[0-9a-f]{12})?)\.json$/.exec(n);
    if (!id) continue;
    const file = path.join(dir, n);
    await scCacheLock(id[2], async () => {
      let m;
      try {
        m = JSON.parse(await fsp.readFile(file, 'utf8'));
      } catch {
        return;
      }
      const r = m && typeof m === 'object' ? fn(m, { pair: !!id[3] }) : 'keep';
      if (r === 'drop') {
        await scCacheDrop({ mp3: path.join(dir, `${id[1]}.mp3`), meta: file }); // (its stems too)
      } else if (r && r !== 'keep') {
        await fsp.writeFile(file, JSON.stringify(r)).catch(() => {});
      }
    });
  }
}
const scUnmark = (m) => {
  const o = { ...m };
  delete o.acct;
  return o;
};
// A removed account's traces: what only it could hear (its previews, its
// Go+ tracks in full, its private tracks) and its own pairs are deleted;
// the other shared copies it fetched stay for everyone, without its mark
// (older versions marked them with its username)
function scCacheForgetAccount(acct) {
  const keys = new Set([`id:${acct.id}`]);
  if (acct.name) keys.add(`u:${acct.name}`);
  return scCacheRewrite((m, f) => {
    if (!keys.has(m.acct)) return 'keep';
    return f.pair || m.full !== true || m.sub || m.priv ? 'drop' : scUnmark(m);
  });
}
// Once: older versions marked every entry with the account's USERNAME. A
// preview keeps its account, now by id (dropped when that account is
// gone); a complete track loses the mark.
async function scCacheForgetNames() {
  if (settings.scCacheNamesGone) return;
  const ids = new Map(scAccounts().filter((a) => a.name).map((a) => [`u:${a.name}`, `id:${a.id}`]));
  await scCacheRewrite((m) => {
    if (typeof m.acct !== 'string' || !m.acct.startsWith('u:')) return 'keep';
    if (m.full === true) return scUnmark(m);
    return ids.has(m.acct) ? { ...m, acct: ids.get(m.acct) } : 'drop';
  });
  settings.scCacheNamesGone = true;
  await saveSettings();
}

// --- How long SoundCloud copies stay ---
// The SoundCloud cache is a temporary playback cache, not a collection:
//  - 2 GB at most: the copies used least recently go first;
//  - 30 days at most for any copy (then fetched again when needed);
//  - Go+ (subscription-only) tracks never outlive the session: deleted when
//    OpenMix quits, and at the next launch if it didn't quit normally;
//  - a copy's stems (sc-cache\stems) leave with it.
// Checked at launch and after downloads. A copy used in the last hours is
// never removed to make room (a deck may hold it), nor one being
// downloaded.
const SC_CACHE_MAX_BYTES = 2 * 1024 ** 3;
const SC_CACHE_MAX_AGE_MS = 30 * 86400e3;
const SC_CACHE_RECENT_MS = 3 * 3600e3;
const scCacheUsed = new Map(); // copy (its mp3) → last use in this session
const scSessionSub = new Set(); // Go+ copies played or stored in this session (their mp3)

// A copy is played or stored: its date of use (in its metadata too, when
// `write`), and a Go+ one is noted for the end of the session
function scCacheNoteUse(id, files, m, write = true) {
  const now = Date.now();
  scCacheUsed.set(files.mp3, now);
  if (m && m.sub) scSessionSub.add(files.mp3);
  if (!write) return;
  scCacheLock(id, async () => {
    const cur = await scCacheRead(files);
    if (cur) await fsp.writeFile(files.meta, JSON.stringify({ ...cur, used: now }));
  }).catch(() => {});
}
// A copy and everything made from it (its stems)
async function scCacheDrop(files) {
  await fsp.rm(files.mp3, { force: true }).catch(() => {});
  await fsp.rm(files.meta, { force: true }).catch(() => {});
  await fsp.rm(path.join(scStemsRoot(), stemsHash(files.mp3)), { recursive: true, force: true }).catch(() => {});
  scCacheUsed.delete(files.mp3);
}

// Applies those rules → { bytes, tracks } left, freed. startup: the last
// session is over (its Go+ copies and download leftovers go). all: the
// explicit "Clear" — every copy except those being downloaded right now.
async function scCacheMaintain({ startup = false, all = false } = {}) {
  const dir = scCacheDir();
  const out = { bytes: 0, tracks: 0, freed: 0 };
  let names = [];
  try {
    names = await fsp.readdir(dir);
  } catch {
    return out;
  }
  const now = Date.now();
  const loading = new Set(scAborts.keys()); // ids being downloaded
  const recent = (mp3, used) => now - Math.max(used || 0, scCacheUsed.get(mp3) || 0) < SC_CACHE_RECENT_MS;
  const copies = new Map(); // <id> or <id>.<tag> → { id, files }
  for (const n of names) {
    let m = /^((\d+)(\.[0-9a-f]{12})?)\.(mp3|json)$/.exec(n);
    if (m) {
      if (!copies.has(m[1])) {
        copies.set(m[1], { id: m[2], files: { mp3: path.join(dir, `${m[1]}.mp3`), meta: path.join(dir, `${m[1]}.json`) } });
      }
      continue;
    }
    // a download's temporary file (see scCacheStore): left by one that was cut
    m = /^(\d+)(\.[0-9a-f]{12})?\.mp3\.[0-9a-f]+\.part$/.exec(n);
    if (m && !loading.has(m[1])) {
      const p = path.join(dir, n);
      const st = await fsp.stat(p).catch(() => null);
      if (startup || all || !st || now - st.mtimeMs > 3600e3) {
        await fsp.rm(p, { force: true }).catch(() => {});
        if (st) out.freed += st.size;
      }
    }
  }
  const kept = [];
  const live = new Set(); // stems folders of the copies that stay
  for (const c of copies.values()) {
    if (loading.has(c.id)) {
      live.add(stemsHash(c.files.mp3));
      continue;
    }
    await scCacheLock(c.id, async () => {
      const st = await fsp.stat(c.files.mp3).catch(() => null);
      let m = null;
      try {
        m = parseJsonObject(await fsp.readFile(c.files.meta, 'utf8'));
      } catch { /* no metadata */ }
      const size = st ? st.size : 0;
      const used = m ? Math.max(Number(m.used) || 0, Number(m.at) || 0) : 0;
      // half a copy (no audio, or no metadata: fetched again anyway), a Go+
      // copy of the last session, or a copy too old
      const drop = all || !size || !m || (startup && m.sub)
        || (now - (Number(m.at) || st.mtimeMs) > SC_CACHE_MAX_AGE_MS && !recent(c.files.mp3, used));
      if (drop) {
        await scCacheDrop(c.files);
        out.freed += size;
      } else {
        kept.push({ c, size, used: used || st.mtimeMs });
      }
    });
  }
  // Over the cap: the copies used least recently go
  let bytes = kept.reduce((a, k) => a + k.size, 0);
  kept.sort((a, b) => a.used - b.used);
  for (const k of kept) {
    if (bytes > SC_CACHE_MAX_BYTES && !recent(k.c.files.mp3, k.used)) {
      await scCacheLock(k.c.id, () => scCacheDrop(k.c.files));
      bytes -= k.size;
      out.freed += k.size;
    } else {
      out.tracks++;
      live.add(stemsHash(k.c.files.mp3));
    }
  }
  out.bytes = bytes;
  // Stems whose copy is gone (none is kept without it)
  let sets = [];
  try {
    sets = await fsp.readdir(scStemsRoot(), { withFileTypes: true });
  } catch { /* no stems */ }
  for (const d of sets) {
    const h = /^(?:tmp-)?([0-9a-f]{12})$/.exec(d.name);
    if (!d.isDirectory() || !h || live.has(h[1]) || stemsRuns.has(path.join(scStemsRoot(), h[1]))) continue;
    await fsp.rm(path.join(scStemsRoot(), d.name), { recursive: true, force: true }).catch(() => {});
  }
  return out;
}
let scCachePruneTimer = null;
function scCachePruneSoon() {
  clearTimeout(scCachePruneTimer);
  scCachePruneTimer = setTimeout(() => scCacheTask(() => scCacheMaintain()), 15000);
}
// OpenMix closing (or restarting): this session's Go+ copies and their stems go
function scCachePurgeSession() {
  const fs = require('fs');
  for (const mp3 of scSessionSub) {
    for (const f of [mp3, mp3.replace(/\.mp3$/i, '.json')]) {
      try { fs.rmSync(f, { force: true }); } catch { /* removed at the next launch */ }
    }
    try { fs.rmSync(path.join(scStemsRoot(), stemsHash(mp3)), { recursive: true, force: true }); } catch { /* same */ }
  }
  scSessionSub.clear();
}
app.on('will-quit', scCachePurgeSession);

// Once: stems older versions made from SoundCloud copies sat with the
// others (stems\); they move next to their copy, and will leave with it
async function scStemsMigrate() {
  if (settings.scStemsMoved) return;
  let names = [];
  try {
    names = await fsp.readdir(scCacheDir());
  } catch { /* no cache */ }
  for (const n of names) {
    if (!/^\d+(\.[0-9a-f]{12})?\.mp3$/.test(n)) continue;
    const hash = stemsHash(path.join(scCacheDir(), n)); // (the path the page had)
    try {
      await fsp.access(path.join(stemsRoot(), hash));
      await fsp.mkdir(scStemsRoot(), { recursive: true });
      await fsp.rename(path.join(stemsRoot(), hash), path.join(scStemsRoot(), hash));
    } catch { /* none for that copy */ }
  }
  settings.scStemsMoved = true;
  await saveSettings();
}

// Path of a SoundCloud track already cached IN FULL (otherwise null) — to
// analyze its key in the background without downloading anything (that
// doesn't count as a use: browsing never keeps a copy longer)
ipcMain.handle('sc-cached-path', async (_e, scId) => {
  try {
    const dir = path.join(app.getPath('userData'), 'sc-cache');
    const dest = path.join(dir, `${String(scId).replace(/[^0-9]/g, '')}.mp3`);
    const st = await fsp.stat(dest);
    const m = JSON.parse(await fsp.readFile(path.join(dir, `${String(scId).replace(/[^0-9]/g, '')}.json`), 'utf8'));
    return st.size > 0 && m.full !== false ? dest : null;
  } catch {
    return null;
  }
});

// Stores a copy that just arrived, under its track's lock: where it goes
// is decided now, from what the cache holds at this moment (another load
// of the track may have ended meanwhile). A complete copy this account
// may already play (or a preview, when ours is one too) is kept as it is:
// nothing is written. Otherwise a preview goes in this account's own pair,
// always; a complete copy in the shared one when that one is empty, or
// holds a preview and this copy is for everyone — else (a copy only
// another account may hear is there, or this one is Go+ / private) in its
// own pair too. So a path once answered never gets another kind of copy.
// The file comes in under a temporary name, then takes its place: never
// read half-written. Cancelled before it starts, or its account removed
// meanwhile: nothing stays. o: { key, own, acct, signal } (sc-fetch-track).
// → { files, m }
function scCacheStore(id, info, buf, o) {
  return scCacheLock(id, async () => {
    const gone = () => !!o.acct && !scAccounts().includes(o.acct);
    if (o.signal.aborted || gone()) throw new Error('Loading cancelled');
    const hit = await scCacheFind(id, o.key, o.own);
    if (hit && (hit.m.full === true || !info.full)) return hit;
    const shared = scCacheFiles(id);
    const sm = info.full ? await scCacheRead(shared) : null;
    const files = info.full && (!sm || (sm.full !== true && !info.sub && !info.priv)) ? shared : scCacheFiles(id, o.key);
    // The account is noted only where it matters, by its id: a preview,
    // a track only that account may hear (sub, priv), its own pair
    const m = { full: info.full, bytes: buf.length, at: Date.now(), warning: info.warning || null };
    if (files !== shared || !info.full || info.sub || info.priv) m.acct = o.key;
    if (info.sub) m.sub = true;
    if (info.priv) m.priv = true;
    const drop = async () => {
      await fsp.rm(files.mp3, { force: true }).catch(() => {});
      await fsp.rm(files.meta, { force: true }).catch(() => {});
      throw new Error('Loading cancelled');
    };
    // The old metadata goes first: a copy is never served with another
    // one's metadata
    await fsp.rm(files.meta, { force: true });
    const tmp = `${files.mp3}.${require('crypto').randomBytes(4).toString('hex')}.part`;
    try {
      await fsp.writeFile(tmp, buf);
      try {
        await fsp.rename(tmp, files.mp3);
      } catch {
        await fsp.writeFile(files.mp3, buf); // (a scanner holding the file: written in place)
      }
    } finally {
      await fsp.rm(tmp, { force: true }).catch(() => {});
    }
    if (gone()) await drop();
    try {
      await fsp.writeFile(files.meta, JSON.stringify(m));
    } catch { /* metadata not written: will re-download, harmless */ }
    // (removed after this: its cleanup, queued then, finds this copy)
    if (gone()) await drop();
    return { files, m };
  });
}

// Downloads the track into the local cache (for playback) — the rest of
// the pipeline (decoding, BPM) is identical to local files. The page asks
// here too for a track whose cache path it kept (history, playlists, the
// saved session): the answer is the copy THIS account may play, at once
// when one is cached (cached: true).
// accountRef: the account the track comes from (its own Go+/private
// tracks), see scAcctFor.
ipcMain.handle('sc-fetch-track', async (_e, scId, accountRef) => {
  try {
    await scCacheIdle();
    const id = String(scId ?? '').replace(/[^0-9]/g, '');
    if (!id) return { ok: false, cancelled: false, error: 'Track not found' };
    await fsp.mkdir(scCacheDir(), { recursive: true });
    const acct = scAcctFor(accountRef);
    const key = scAcctKey(acct);
    const own = scAcctOwnKey(accountRef);
    // The cache is reused only if it is PROVEN complete, or if it comes from
    // the SAME account (see scCacheFind). A file without a metadata file
    // comes from a version that couldn't detect previews: re-download it
    // once — this is the automatic purge of previews already on disk.
    const hit = await scCacheFind(id, key, own);
    if (hit) {
      scCacheNoteUse(id, hit.files, hit.m);
      return { ok: true, cached: true, path: hit.files.mp3, full: hit.m.full !== false, warning: hit.m.warning || null };
    }
    const ac = new AbortController();
    ac.acct = acct; // removing that account stops it (sc-remove-account)
    scAborts.set(String(scId), ac);
    scLoads.add(ac);
    // Where the copy goes is decided once it is complete (scCacheStore)
    let stored = null;
    const store = async (info, buf) => {
      stored = await scCacheStore(id, info, buf, { key, own, acct, signal: ac.signal });
      return stored.files.mp3;
    };
    try {
      await scTry(() => scDownloadToFile(id, store, acct, ac.signal));
    } finally {
      scLoads.delete(ac);
      if (scAborts.get(String(scId)) === ac) scAborts.delete(String(scId));
    }
    // (stored, even if cancelled just now: it stays in the cache, under
    // its rules — see scCacheMaintain)
    scCacheNoteUse(id, stored.files, stored.m, Date.now() - (Number(stored.m.at) || 0) > 60000); // (a copy already there: its date of use)
    scCachePruneSoon();
    if (ac.signal.aborted) return { ok: false, cancelled: true, error: 'Loading cancelled' };
    return { ok: true, path: stored.files.mp3, full: stored.m.full !== false, warning: stored.m.warning || null };
  } catch (err) {
    const cancelled = /cancelled|abort/i.test(String(err && (err.name + err.message)));
    return { ok: false, cancelled, error: cancelled ? 'Loading cancelled' : String(err.message || err) };
  }
});

// ---------------------------------------------------------------------------
// ⚙ Privacy & data: what OpenMix keeps on this PC, and erasing it
// ---------------------------------------------------------------------------
// All of it sits in the data folder (%APPDATA%\Turbo Mix):
//  - turbo-mix-cache.json (+ .bak, damaged copies set aside): the library —
//    analyses, grids, cues, playlists, the play history;
//  - turbo-settings.json (+ .bak): the settings and the SoundCloud sign-ins
//    (encrypted, see sealSecret); yt-cookies.bin: the YouTube sign-in
//    (encrypted);
//  - sc-cache: the SoundCloud playback cache and its stems (2 GB, 30 days,
//    Go+ tracks for the session only: see scCacheMaintain);
//  - stems: the stems of local files (size cap: see stemsPrune);
//  - Chromium's own folders: its HTTP cache, the page's Local Storage
//    (interface settings, MIDI mappings, the saved session, the sampler…),
//    cookies;
//  - logs, when there are any; bin: OpenMix's copy of yt-dlp (a program).
// Music downloaded or filed by the user (Music\OpenMix…) is never touched.
const CHROMIUM_CACHES = ['Cache', 'Code Cache', 'GPUCache', 'DawnCache', 'DawnGraphiteCache', 'DawnWebGPUCache', 'Shared Dictionary'];
async function pathBytes(p, depth = 0) {
  let st;
  try {
    st = await fsp.lstat(p);
  } catch {
    return 0;
  }
  if (!st.isDirectory()) return st.isFile() ? st.size : 0;
  if (depth > 8) return 0;
  let names = [];
  try {
    names = await fsp.readdir(p);
  } catch {
    return 0;
  }
  let total = 0;
  for (const n of names) total += await pathBytes(path.join(p, n), depth + 1);
  return total;
}
// A JSON file and what sits next to it: its backup, temporary and damaged copies
async function jsonFilesBytes(file) {
  const dir = path.dirname(file);
  const name = path.basename(file);
  const base = path.basename(file, '.json');
  let names = [];
  try {
    names = await fsp.readdir(dir);
  } catch {
    return 0;
  }
  let total = 0;
  for (const n of names) {
    if (n === name || n.startsWith(`${name}.`) || n.startsWith(`${base}.corrupt-`)) total += await pathBytes(path.join(dir, n));
  }
  return total;
}
// The damaged copies of a file that were set aside (see jsonSetAside)
async function jsonDropAside(file) {
  const dir = path.dirname(file);
  const base = path.basename(file, '.json');
  let names = [];
  try {
    names = await fsp.readdir(dir);
  } catch {
    return;
  }
  for (const n of names) {
    if (n.startsWith(`${base}.corrupt-`)) await fsp.rm(path.join(dir, n), { force: true }).catch(() => {});
  }
}

// What each part weighs (bytes), and the counts the screen shows
ipcMain.handle('data-usage', async () => {
  const data = app.getPath('userData');
  let scBytes = 0;
  let scTracks = 0;
  for (const n of await fsp.readdir(scCacheDir()).catch(() => [])) {
    if (n === 'stems') continue;
    if (/\.mp3$/i.test(n)) scTracks++;
    scBytes += await pathBytes(path.join(scCacheDir(), n));
  }
  const local = await stemsScan(stemsRoot(), false);
  const fromSc = await stemsScan(scStemsRoot(), false);
  let browser = 0;
  for (const n of CHROMIUM_CACHES) browser += await pathBytes(path.join(data, n));
  return {
    dir: data,
    library: { bytes: await jsonFilesBytes(cachePath()), entries: cacheStats.entries, history: cacheStats.history },
    settings: { bytes: await jsonFilesBytes(settingsPath()) },
    scCache: { bytes: scBytes, tracks: scTracks, maxBytes: SC_CACHE_MAX_BYTES, maxDays: SC_CACHE_MAX_AGE_MS / 86400e3 },
    stems: {
      bytes: [...local, ...fromSc].reduce((a, s) => a + s.bytes, 0),
      sets: local.length + fromSc.length,
      scBytes: fromSc.reduce((a, s) => a + s.bytes, 0), // (included in bytes)
      maxBytes: stemsCapBytes(),
      defaultGB: STEMS_DEFAULT_GB
    },
    browser: { bytes: browser },
    logs: { bytes: await pathBytes(path.join(data, 'logs')) },
    accounts: { soundcloud: scAccounts().length, youtube: await ytHasData() }
  };
});

// The stems cache's size cap, in GB (1 to 2000)
ipcMain.handle('data-set-stems-cap', async (_e, gb) => {
  const v = Math.round(Number(gb));
  if (!Number.isFinite(v) || v < 1 || v > 2000) return { ok: false };
  settings.stemsCacheGB = v;
  await saveSettings();
  stemsPruneSoon();
  return { ok: true, maxBytes: stemsCapBytes() };
});

// Every sign-in OpenMix keeps — all the SoundCloud accounts (friends'
// included), the YouTube sign-in — the yes to the default browser's
// session (asked again), and the cookies of the window's own session. The
// library, its analyses and the other settings stay. At SoundCloud, each
// session stays valid until it expires (as when one account is removed).
async function forgetSignIns() {
  const accounts = scAccounts().splice(0);
  for (const ac of scLoads) if (accounts.includes(ac.acct)) ac.abort();
  for (const a of accounts) {
    a.token = null;
    scSealed.delete(a);
  }
  settings.scCookieMigrated = true; // the 0.1 browser cookie is never adopted again
  delete settings.ytBrowserCookies;
  scProbe = { at: 0, key: null, dead: false, pending: null };
  await saveSettings(); // (its backup too: the same content)
  await jsonDropAside(settingsPath());
  for (const a of accounts) scCacheTask(() => scCacheForgetAccount(a));
  await ytSignOut();
  // cookies only: the session's Local Storage holds the page's settings
  // and MIDI mappings
  const ses = session.defaultSession;
  await ses.clearStorageData({ storages: ['cookies'] }).catch(() => {});
  await ses.clearAuthCache().catch(() => {});
  await ses.cookies.flushStore().catch(() => {});
}

// kind: 'sc-cache' (the SoundCloud copies and their stems), 'stems' (all
// the stems), 'signins' (see forgetSignIns) → { ok, freed? } (bytes). The
// play history is the page's to clear (library.clearHistory): it lives in
// the library file the page writes.
ipcMain.handle('data-clear', async (_e, kind) => {
  if (wiping) return { ok: false };
  try {
    if (kind === 'sc-cache') {
      const r = await scCacheTask(() => scCacheMaintain({ all: true }));
      return { ok: true, freed: (r && r.freed) || 0 };
    }
    if (kind === 'stems') {
      const r = await stemsTask(() => stemsPrune(0, false));
      return { ok: true, freed: r.freed };
    }
    if (kind === 'signins') {
      await forgetSignIns();
      return { ok: true };
    }
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
  return { ok: false, error: 'unknown' };
});

// "Delete all my OpenMix data". Asked again here, in a native dialog the
// page can't answer by itself (texts: the page's wording, see
// confirmDialogFrom). Then what runs stops and what can go goes at once;
// the rest — the files Chromium keeps open — goes at the next launch,
// before anything opens them (wipeDataFolderAtLaunch). The page then
// clears its own storage and calls data-wipe-restart.
// → { ok, relaunch } (false: the portable build, the user starts it again)
let wipeConfirmOpen = false;
ipcMain.handle('data-wipe-all', async (_e, texts) => {
  if (wiping) return { ok: true, relaunch: !isPortableCopy() };
  if (wipeConfirmOpen) return { ok: false };
  wipeConfirmOpen = true;
  let choice = 0;
  try {
    const opts = confirmDialogFrom(texts, { title: 'Delete all your OpenMix data?', ok: 'Delete everything', detailMax: 1200 });
    choice = (await dialog.showMessageBox(win, opts)).response;
  } catch {
    choice = 0; // no dialog: nothing happens
  } finally {
    wipeConfirmOpen = false;
  }
  if (choice !== 1) return { ok: false, cancelled: true };
  try {
    require('fs').writeFileSync(wipeMarkerPath(), new Date().toISOString());
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
  wiping = true; // nothing is written any more (library, settings, sign-ins)
  for (const ac of scLoads) ac.abort();
  for (const p of ytdlpJobs.values()) ytdlpKill(p);
  for (const p of stemsChildren) {
    try { p.kill(); } catch { /* already finished */ }
  }
  ytJarGen++;
  ytJarMem = null;
  for (const ses of [...ytLoginSessions]) ytForgetSession(ses);
  for (const a of scAccounts()) a.token = null;
  const data = app.getPath('userData');
  for (const n of await fsp.readdir(data).catch(() => [])) {
    if (/^(turbo-settings|turbo-mix-cache)\./.test(n) || /^yt-cookies\./.test(n) || n === 'restore-once') {
      await fsp.rm(path.join(data, n), { force: true }).catch(() => {});
    }
  }
  for (const n of ['sc-cache', 'stems', 'logs']) {
    await fsp.rm(path.join(data, n), { recursive: true, force: true }).catch(() => {});
  }
  const ses = session.defaultSession;
  await ses.clearStorageData().catch(() => {});
  await ses.clearCache().catch(() => {});
  await ses.clearAuthCache().catch(() => {});
  return { ok: true, relaunch: !isPortableCopy() };
});
ipcMain.handle('data-wipe-restart', () => {
  if (!wiping) return false;
  const relaunch = !isPortableCopy();
  setTimeout(() => {
    if (relaunch) {
      try { app.relaunch(); } catch { /* the data goes at the next start anyway */ }
    }
    app.exit(0);
  }, 300);
  return { ok: true, relaunch };
});

// The launch after it: the data folder is emptied before anything opens
// it (called at the top of this file, so only function declarations and
// what is defined before that call). bin (OpenMix's yt-dlp) stays. What
// can't be deleted yet (still locked): the next launch tries again.
function wipeMarkerPath() {
  return path.join(app.getPath('userData'), 'wipe-pending');
}
function wipeDataFolderAtLaunch() {
  const fs = require('fs');
  const dir = app.getPath('userData');
  if (!fs.existsSync(wipeMarkerPath())) return;
  let names = [];
  try {
    names = fs.readdirSync(dir);
  } catch {
    return;
  }
  let left = 0;
  for (const n of names) {
    if (n === 'wipe-pending' || n === 'bin') continue;
    try {
      fs.rmSync(path.join(dir, n), { recursive: true, force: true, maxRetries: 3, retryDelay: 100 });
    } catch {
      left++;
    }
  }
  if (!left) {
    try { fs.rmSync(wipeMarkerPath(), { force: true }); } catch { /* done again next time */ }
  }
  console.log(`[data] OpenMix data deleted${left ? ` (${left} items still in use: next launch)` : ''}`);
}

// Manual library cleanup (see library.pruneMissing): which of these files
// are gone — their folder is there, they aren't. A file whose folder can't
// be reached (USB drive unplugged, NAS off) is never reported as gone: it
// counts as unknown. → { missing: [paths], unknown }
ipcMain.handle('paths-check', async (_e, list) => {
  const files = (Array.isArray(list) ? list : [])
    .filter((p) => typeof p === 'string' && p.length < 4096 && path.isAbsolute(p) && !/^[\\/]{2}[.?][\\/]/.test(p))
    .slice(0, 50000);
  const folders = new Map(); // folder → promise of "it is there" (one look each, 3 s at most)
  const missing = [];
  let unknown = 0;
  const check = async (p) => {
    const dir = path.dirname(p);
    if (!folders.has(dir)) {
      folders.set(dir, Promise.race([fsp.stat(dir).then((s) => s.isDirectory(), () => false), sleep(3000).then(() => false)]));
    }
    if (!(await folders.get(dir))) {
      unknown++;
      return;
    }
    try {
      await fsp.access(p);
    } catch (err) {
      if (err && err.code === 'ENOENT') missing.push(p);
      else unknown++;
    }
  };
  for (let i = 0; i < files.length; i += 16) await Promise.all(files.slice(i, i + 16).map(check));
  return { missing, unknown };
});

// Length of an audio file from its headers (see mediaDuration), or null —
// the background analysis leaves very long files (DJ mixes, recordings) to
// an explicit load
ipcMain.handle('media-duration', async (_e, p) => {
  const file = readablePath(p);
  return file ? mediaDuration(file) : null;
});
