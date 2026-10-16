const electron = require('electron');
const { app, BrowserWindow, dialog, session, Menu, shell } = electron;
const path = require('path');
const fsp = require('fs').promises;
const { fileURLToPath } = require('url');

const AUDIO_EXT = new Set(['.mp3', '.wav', '.flac', '.ogg', '.m4a', '.aac', '.opus', '.webm']);

let win = null;

// DATA stays in the historical "Turbo Mix" folder whatever the display
// name (the OpenMix rename must NEVER lose the library, the analyses,
// the cues or the SoundCloud session)
app.setPath('userData', path.join(app.getPath('appData'), 'Turbo Mix'));

// --- OpenMix's own page ---
// The only page that gets window.api: src/index.html in the main window.
// Compared as a file path, case-insensitively (Chromium upper-cases the
// drive letter). Query and hash are ignored: the language-switch reload
// stays the same page.
const APP_PAGE = path.join(__dirname, 'src', 'index.html').toLowerCase();
function isAppPage(url) {
  try {
    const u = new URL(String(url || ''));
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
  try {
    return JSON.parse(require('fs').readFileSync(settingsPath(), 'utf8')).vstEnabled === true;
  } catch {
    return false;
  }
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
  // One-time cleanup (see purgeLegacySession), before the page asks for the
  // SoundCloud accounts. The window never waits more than 5 s for it.
  await Promise.race([purgeLegacySession(), new Promise((resolve) => setTimeout(resolve, 5000))]);
  createWindow();
});
app.on('window-all-closed', () => app.quit());

// --- Persistent main-side settings (SoundCloud token, client_id) ---
// (a function declaration: vstEnabledAtLaunch, at the top, reads it too)
function settingsPath() {
  return path.join(app.getPath('userData'), 'turbo-settings.json');
}
let settings = {};
async function loadSettings() {
  try {
    settings = JSON.parse(await fsp.readFile(settingsPath(), 'utf8'));
  } catch {
    settings = {};
  }
}
async function saveSettings() {
  try {
    // Backward-compat mirror: an older version of the app only knows
    // settings.scToken — account 0's token is mirrored there on every
    // save so that a rollback doesn't lose the session
    if (Array.isArray(settings.scAccounts)) {
      settings.scToken = (settings.scAccounts[0] && settings.scAccounts[0].token) || null;
    }
    await fsp.writeFile(settingsPath(), JSON.stringify(settings));
  } catch { /* non-blocking */ }
}

// Connected SoundCloud accounts (b2b: mine + my buddy's), each with ITS
// OWN token. Lazy migration from the old single-account scToken setting
// — the guard tests the PRESENCE of the array (even empty), never
// scToken: otherwise the backward-compat mirror above would rerun the
// migration in a loop and resurrect deleted accounts.
function scAccounts() {
  if (!Array.isArray(settings.scAccounts)) {
    settings.scAccounts = settings.scToken
      ? [{ name: null, token: settings.scToken, fromCookie: true }]
      : [];
    // The historical token came from the default session's cookie: the
    // migration counts as adoption, that cookie will never be read again
    if (settings.scToken) settings.scCookieMigrated = true;
    saveSettings();
  }
  return settings.scAccounts;
}

// Account to use for a request: the requested one if it still has a token,
// otherwise the first valid account, otherwise null (anonymous client_id request)
function scAcctOrDefault(accountIdx) {
  const accounts = scAccounts();
  const acct = accountIdx != null ? accounts[accountIdx] : null;
  if (acct && acct.token) return acct;
  return accounts.find(a => a.token) || null;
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

async function walk(dir, out, depth = 0) {
  if (depth > 6) return;
  if (out.length > 4000) return; // cap: a drive root must not drown the app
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
      await walk(p, out, depth + 1);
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

ipcMain.handle('scan-folder', async (_e, dir) => {
  const out = [];
  await walk(dir, out);
  out.sort((a, b) => a.name.localeCompare(b.name, 'fr', { sensitivity: 'base' }));
  return out;
});

// --- What the page may read from disk (read-file, read-cover) ---
// Audio, wherever the user keeps music, plus the video containers yt-dlp
// falls back to on sites without an audio-only stream (TikTok, X…) and
// that Rekordbox collections can point to. Never the settings, the cookies
// or anything else in the data folder: there, only the audio caches listed
// below may be read (a new audio cache in the data folder goes in the list).
const READABLE_EXT = new Set([...AUDIO_EXT, '.aif', '.aiff', '.mp4', '.m4v', '.mov', '.mkv', '.mka']);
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

ipcMain.handle('cache-load', async () => {
  try {
    return JSON.parse(await fsp.readFile(cachePath(), 'utf8'));
  } catch {
    return {};
  }
});

ipcMain.handle('cache-save', async (_e, obj) => {
  try {
    await fsp.writeFile(cachePath(), JSON.stringify(obj));
    return true;
  } catch {
    return false;
  }
});

// SYNCHRONOUS version for app shutdown: blocks until written to disk —
// quitting can no longer cut off a beatgrid save mid-flight
ipcMain.on('cache-save-sync', (e, obj) => {
  try {
    require('fs').writeFileSync(cachePath(), JSON.stringify(obj));
    e.returnValue = true;
  } catch {
    e.returnValue = false;
  }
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
  // it isn't in their library
  const url = guestLink(v.url, SC_PAGE_RE);
  const art = guestLink(v.art, SC_ART_RE);
  if (url) cur.url = url;
  if (art) cur.art = art;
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

ipcMain.handle('stems-separate', async (_e, trackPath) => {
  const { spawn } = require('child_process');
  const crypto = require('crypto');
  const fs = require('fs');
  try {
    const hash = crypto.createHash('md5').update(trackPath).digest('hex').slice(0, 12);
    const outRoot = path.join(app.getPath('userData'), 'stems');
    const finalDir = path.join(outRoot, hash);
    const names = ['vocals', 'drums', 'bass', 'other'];
    const stems = {};
    let allCached = true;
    for (const n of names) {
      stems[n] = path.join(finalDir, `${n}.wav`);
      if (!fs.existsSync(stems[n])) allCached = false;
    }
    if (allCached) return { ok: true, stems };

    const py = await findDemucsPython();
    if (!py) {
      return {
        ok: false,
        error: 'Demucs not found — install it with “py -m pip install demucs” then try again'
      };
    }
    await fsp.mkdir(finalDir, { recursive: true });
    const tmpOut = path.join(outRoot, `tmp-${hash}`);
    await fsp.rm(tmpOut, { recursive: true, force: true });
    const result = await new Promise((resolve) => {
      // Forced UTF-8: a title with "—" or "ä" crashed Demucs's console
      // output on Windows (cp1252 encoding)
      const p = spawn(py, ['-m', 'demucs', '-n', 'htdemucs', '-o', tmpOut, trackPath], {
        windowsHide: true,
        env: { ...process.env, PYTHONIOENCODING: 'utf-8', PYTHONUTF8: '1' }
      });
      // LOW PRIORITY: Demucs must NEVER steal CPU from the playing audio —
      // otherwise the sound crackles and the controller responds seconds
      // late during separation
      try { require('os').setPriority(p.pid, 19); } catch { /* already dead */ }
      let err = '';
      p.stderr.on('data', (d) => { err = (err + d).slice(-4000); });
      p.on('error', () => resolve({ code: -1, err: 'python not found' }));
      p.on('close', (code) => resolve({ code, err }));
    });
    if (result.code !== 0) {
      const last = String(result.err || '').trim().split(/\r?\n/).filter(Boolean).pop() || '';
      console.log(`[midi] stems: Demucs failed (${result.code}) ${last}`);
      await fsp.rm(tmpOut, { recursive: true, force: true }).catch(() => {});
      // the remembered python no longer works (uninstalled?): search again
      if (result.code === -1) { demucsPy = null; delete settings.demucsPython; }
      return { ok: false, error: `Demucs failed${last ? ` — ${last.slice(0, 140)}` : ''}` };
    }
    // Output folder: Demucs names it after the file — take the one it
    // actually created (no guessing about dots/accents)
    const modelDir = path.join(tmpOut, 'htdemucs');
    const sub = (await fsp.readdir(modelDir).catch(() => []))[0];
    const src = sub ? path.join(modelDir, sub) : path.join(modelDir, path.parse(trackPath).name);
    for (const n of names) {
      await fsp.copyFile(path.join(src, `${n}.wav`), stems[n]);
    }
    await fsp.rm(tmpOut, { recursive: true, force: true });
    return { ok: true, stems };
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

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
    return { ok: true, path: target, name: path.basename(target), moves: remapMoves(files, src, target) };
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
    if (!AUDIO_EXT.has(path.extname(file).toLowerCase())) return { ok: false, error: 'not an audio file' };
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
// Standard VST3 folder + the folders added in ⚙
function vstFolders() {
  const std = path.join(process.env.CommonProgramFiles || 'C:\\Program Files\\Common Files', 'VST3');
  const extra = Array.isArray(settings.vstFolders) ? settings.vstFolders : [];
  // OPENMIX_VST_PATH (folders separated by ;) — developers, test plugins
  const env = (process.env.OPENMIX_VST_PATH || '').split(';').filter(Boolean);
  return [...new Set([std, ...extra, ...env].filter(Boolean))];
}

ipcMain.handle('vst-info', async () => {
  if (process.platform !== 'win32') return { available: false, reason: 'Windows only for now' };
  // VST3 mode off (see vstMode): no worker, no plugin scan
  if (!vstMode) return { available: false, reason: 'disabled' };
  const modulePath = vstModulePath();
  try {
    await fsp.access(modulePath);
  } catch {
    return {
      available: false,
      reason: app.isPackaged ? 'not included in this build' : 'native host not built (npm run build:vst)'
    };
  }
  let owner = null;
  try { owner = win.getNativeWindowHandle().readBigUInt64LE(0).toString(); } catch { /* no owner */ }
  return { available: true, modulePath, owner, folders: vstFolders() };
});

// The ⚙ switch: `enabled` is the saved choice, `active` the mode this
// launch runs in (they differ until OpenMix restarts)
const vstModeInfo = () => ({
  supported: process.platform === 'win32',
  enabled: settings.vstEnabled === true,
  active: vstMode
});
ipcMain.handle('vst-mode', () => vstModeInfo());
ipcMain.handle('vst-set-enabled', async (_e, on) => {
  if (process.platform === 'win32') {
    settings.vstEnabled = on === true;
    await saveSettings();
  }
  return vstModeInfo();
});

// Restart asked by the page (VST3 mode switched in ⚙), once it has saved
// its state: the decks come back paused where they were (restore-once)
ipcMain.handle('app-restart', async () => {
  try {
    await fsp.writeFile(path.join(app.getPath('userData'), 'restore-once'), '');
  } catch { /* the decks start empty */ }
  try { session.defaultSession.flushStorageData(); } catch { /* nothing to write */ }
  setTimeout(() => {
    app.relaunch();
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
  // YouTube now requires a JavaScript runtime: we lend yt-dlp the Node.js
  // BUNDLED with Electron (ELECTRON_RUN_AS_NODE) — nothing to install
  const args = [
    ...c.args,
    '--js-runtimes', `node:${process.execPath}`,
    ...(await ytCookieArgs(!!opts.browserCookies)), // signed-in YouTube account (age-restricted videos)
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
  const code = await new Promise((resolve) => {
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
  const cancelled = ytdlpJobs.get(id) && ytdlpJobs.get(id)._omCancelled;
  ytdlpJobs.delete(id);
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
// thumbnail — without downloading anything
ipcMain.handle('ytdlp-search', async (_e, query, n = 20) => {
  const { spawn } = require('child_process');
  const c = await findYtDlp();
  if (!c) return { ok: false, error: 'yt-dlp not installed' };
  const q = String(query || '').trim().slice(0, 200);
  if (!q) return { ok: true, items: [] };
  const count = Math.max(1, Math.min(40, n | 0));
  const cookieArgs = await ytCookieArgs();
  return new Promise((resolve) => {
    let out = '';
    let err = '';
    let p;
    try {
      p = spawn(c.exe, [...c.args, ...cookieArgs, '--flat-playlist', '-J', '--no-warnings', '--encoding', 'utf-8',
        `ytsearch${count}:${q}`], { windowsHide: true, env: { ...process.env, PYTHONIOENCODING: 'utf-8' } });
    } catch (ex) {
      resolve({ ok: false, error: String(ex.message || ex) });
      return;
    }
    const t = setTimeout(() => { try { p.kill(); } catch { /* nothing */ } }, 40000);
    p.stdout.on('data', (d) => { out += d; });
    p.stderr.on('data', (d) => { err = (err + d).slice(-2000); });
    p.on('error', (ex) => { clearTimeout(t); resolve({ ok: false, error: String(ex.message || ex) }); });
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
        resolve({ ok: false, error: (err.trim().split(/\r?\n/).pop() || 'search failed').replace(/^ERROR:\s*/, '') });
      }
    });
  });
});

// --- YOUTUBE / GOOGLE ACCOUNT for yt-dlp ---
// Age-restricted videos ("Sign in to confirm your age") and YouTube's bot
// checks need a signed-in account. The user signs in to Google in an
// OpenMix window (persistent session of its own); its YouTube/Google
// cookies are then exported to a Netscape cookie file that yt-dlp reads
// with --cookies. The window is closed right after the login, so YouTube
// stops rotating the cookies and the exported ones stay valid (the method
// the yt-dlp wiki recommends).
const YT_PARTITION = 'persist:youtube-login';
const ytCookiesFile = () => path.join(app.getPath('userData'), 'yt-cookies.txt');
// Plain Chrome user agent: Google refuses sign-ins from browsers that
// announce themselves as Electron
const chromeUA = () => `Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/${process.versions.chrome} Safari/537.36`;

async function ytWriteCookies(ses) {
  const all = await ses.cookies.get({});
  const keep = all.filter((c) => /(^|\.)(youtube\.com|google\.[a-z.]+)$/i.test(String(c.domain || '').replace(/^\./, '')));
  const later = Math.floor(Date.now() / 1000) + 180 * 86400;
  const lines = ['# Netscape HTTP Cookie File', '# Exported by OpenMix for yt-dlp — do not share this file', ''];
  for (const c of keep) {
    const sub = !c.hostOnly;
    const dom = sub && !c.domain.startsWith('.') ? `.${c.domain}` : c.domain;
    // session cookies get an expiry: yt-dlp would skip them otherwise
    const exp = c.expirationDate ? Math.floor(c.expirationDate) : later;
    lines.push([dom, sub ? 'TRUE' : 'FALSE', c.path || '/', c.secure ? 'TRUE' : 'FALSE', exp, c.name, c.value].join('\t'));
  }
  const signedIn = keep.some((c) => c.name === 'LOGIN_INFO' && /youtube\.com$/i.test(c.domain));
  // not signed in (window closed before the end): no cookie file at all
  if (!signedIn) {
    await fsp.rm(ytCookiesFile(), { force: true }).catch(() => {});
    return false;
  }
  await fsp.writeFile(ytCookiesFile(), lines.join('\n') + '\n', 'utf8');
  return true;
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

function ytLoginWindow() {
  return new Promise((resolve) => {
    const ses = session.fromPartition(YT_PARTITION);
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
    let done = false;
    // (closing the window by hand after signing in counts too)
    const finish = async () => {
      if (done) return;
      done = true;
      clearInterval(timer);
      let signedIn = false;
      try { signedIn = await ytWriteCookies(ses); } catch { /* nothing exported */ }
      resolve(signedIn);
      if (!lw.isDestroyed()) lw.close();
    };
    // LOGIN_INFO on youtube.com = signed in on YouTube (set once Google
    // redirects back to youtube.com); a short delay lets the other cookies land
    const timer = setInterval(async () => {
      try {
        const c = await ses.cookies.get({ name: 'LOGIN_INFO' });
        if (c.some((k) => /youtube\.com$/i.test(k.domain)) && !done) setTimeout(finish, 2500);
      } catch { /* try again */ }
    }, 800);
    lw.on('closed', () => { finish(); });
  });
}

ipcMain.handle('yt-login', async () => {
  try {
    const ok = await ytLoginWindow();
    return { ok };
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

ipcMain.handle('yt-logout', async () => {
  try { await session.fromPartition(YT_PARTITION).clearStorageData(); } catch { /* nothing */ }
  await fsp.rm(ytCookiesFile(), { force: true }).catch(() => {});
  return { ok: true };
});

ipcMain.handle('yt-account', async () => {
  const browser = await defaultBrowser();
  try {
    const txt = await fsp.readFile(ytCookiesFile(), 'utf8');
    return { signedIn: /\tLOGIN_INFO\t/.test(txt), browser };
  } catch {
    return { signedIn: false, browser };
  }
});

// Cookies for yt-dlp: the account signed in through OpenMix first; else,
// when asked (useBrowser: retry of a video that needs a sign-in), the
// session of the default browser
async function ytCookieArgs(useBrowser) {
  try {
    await fsp.access(ytCookiesFile());
    return ['--cookies', ytCookiesFile()];
  } catch { /* no OpenMix sign-in */ }
  if (useBrowser) {
    const b = await defaultBrowser();
    if (b) return ['--cookies-from-browser', b.id];
  }
  return [];
}

ipcMain.handle('ytdlp-cancel', async (_e, id) => {
  const p = ytdlpJobs.get(id);
  if (!p) return false;
  p._omCancelled = true;
  try {
    if (process.platform === 'win32') {
      // yt-dlp.exe spawns a child process: kill the whole tree
      require('child_process').spawn('taskkill', ['/pid', String(p.pid), '/T', '/F'], { windowsHide: true });
    } else {
      p.kill();
    }
  } catch { /* already finished */ }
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
    for (const it of items) {
      if (!it.path) { skipped++; continue; }
      const ext = path.extname(it.path) || '.mp3';
      const fname = `${String(n + 1).padStart(2, '0')} - ${clean(it.name)}${ext}`;
      try {
        await fsp.copyFile(it.path, path.join(dir, fname));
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
    return { ok: true, count: n, skipped, dir };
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
  const accounts = scAccounts(); // also triggers the scToken migration along the way
  if (settings.scCookieMigrated) return;
  settings.scCookieMigrated = true; // even on failure: a single attempt
  try {
    const cookies = await session.defaultSession.cookies.get({ name: 'oauth_token' });
    const c = cookies.find(k => k.domain.includes('soundcloud.com') && k.value);
    // fromCookie: when this account is removed we'll know the cookie must
    // ALSO be removed from the default session
    if (c) accounts.push({ name: null, token: c.value, fromCookie: true });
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
// cookie) is retrieved once the user is logged in.
function scLoginWindow() {
  return new Promise((resolve) => {
    // EPHEMERAL partition (no "persist:" prefix = in-memory session,
    // discarded on close): every login starts from a BLANK page.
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
    // IN-PLACE reconnection: same account already known → REUSE its index,
    // the acctIdx tagged on rows already displayed stay valid
    const existing = accounts.findIndex(a => name && a.name === name);
    if (existing >= 0) {
      if (accounts[existing].token) {
        await saveSettings(); // freshly learned names are worth keeping
        return { ok: false, error: `Account ${name} already connected` };
      }
      accounts[existing].token = token;
      await saveSettings();
      return { ok: true, name, index: existing };
    }
    accounts.push({ name, token });
    await saveSettings();
    return { ok: true, name, index: accounts.length - 1 };
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

// Removes an account from the list (right-click on its 👤 row in the UI)
ipcMain.handle('sc-remove-account', async (_e, idx) => {
  try {
    const accounts = scAccounts();
    const acct = accounts[idx];
    if (!acct) return { ok: false, error: 'Unknown account' };
    accounts.splice(idx, 1);
    // Account inherited from the historical browser session: ALSO remove the
    // cookie from the default session, otherwise the token would linger on disk
    if (acct.fromCookie) {
      try {
        await session.defaultSession.cookies.remove('https://soundcloud.com', 'oauth_token');
      } catch { /* already gone */ }
    }
    await saveSettings();
    return { ok: true, accounts: accounts.map(a => ({ name: a.name, expired: !a.token })) };
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

ipcMain.handle('sc-status', async () => {
  await scAdoptCookieToken();
  const accounts = scAccounts();
  return {
    connected: accounts.some(a => a.token),
    accounts: accounts.map(a => ({ name: a.name, expired: !a.token }))
  };
});

// Playlists OF THE REQUESTED ACCOUNT (accountIdx): the user's own +
// those in their library. No index → account 0, as before multi-account.
ipcMain.handle('sc-my-playlists', async (_e, accountIdx) => {
  try {
    await scAdoptCookieToken();
    const idx = accountIdx ?? 0;
    const acct = scAccounts()[idx];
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
      return { ok: true, username: me.username, accountIdx: idx, playlists: items };
    });
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});

// All LIKED tracks of the requested account (paginated) — no index: account 0
ipcMain.handle('sc-my-likes', async (_e, accountIdx) => {
  try {
    await scAdoptCookieToken();
    const idx = accountIdx ?? 0;
    const acct = scAccounts()[idx];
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
          const t = it.track || it;
          if (t && t.id) raw.push(t);
        }
        url = r.next_href
          ? r.next_href + (cid && !r.next_href.includes('client_id') ? `&client_id=${cid}` : '')
          : null;
      }
      const tracks = await scHydrateTracks(raw, cid, acct);
      return { ok: true, username: me.username, accountIdx: idx, tracks: tracks.map(scSimplifyTrack) };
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
  return tracks
    .map(t => (t.title ? t : byId.get(t.id)))
    .filter(Boolean);
}

// Resolves a SoundCloud URL: playlist -> tracks; profile -> list of playlists.
// accountIdx = account whose token goes with the requests (private / Go+
// playlists); failing that, the first valid account, otherwise anonymous.
ipcMain.handle('sc-resolve', async (_e, url, accountIdx) => {
  try {
    if (!/^https?:\/\/(www\.|m\.|on\.)?soundcloud\.com\//.test(url.trim())) {
      return { ok: false, error: 'This is not a soundcloud.com link' };
    }
    const acct = scAcctOrDefault(accountIdx);
    return await scTry(async () => {
    const cid = await scEnsureClientId();
    const obj = await scGetJson(`${SC_API}/resolve?url=${encodeURIComponent(url.trim())}&client_id=${cid}`, acct);

    if (obj.kind === 'playlist') {
      const tracks = await scHydrateTracks(obj.tracks || [], cid, acct);
      return { ok: true, kind: 'playlist', title: obj.title, tracks: tracks.map(scSimplifyTrack) };
    }
    if (obj.kind === 'user') {
      const pl = await scGetJson(`${SC_API}/users/${obj.id}/playlists?client_id=${cid}&limit=50`, acct);
      const items = (pl.collection || []).map(p => ({
        scPlaylist: true,
        permalink: p.permalink_url,
        name: p.title,
        trackCount: p.track_count
      }));
      return { ok: true, kind: 'user', title: obj.username, playlists: items };
    }
    if (obj.kind === 'track') {
      return { ok: true, kind: 'playlist', title: obj.title, tracks: [scSimplifyTrack(obj)] };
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
async function scSearchTracks(query, accountIdx, opts = {}) {
  try {
    const q = String(query || '').trim();
    if (!q) return { ok: false, error: 'Empty search' };
    const acct = opts.anonymous ? null : scAcctOrDefault(accountIdx);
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
      return { ok: true, tracks };
    });
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
}
ipcMain.handle('sc-search', (_e, query, accountIdx) => scSearchTracks(query, accountIdx));

// Opens a link in the system BROWSER (clickable guest page)
ipcMain.handle('open-external', (_e, url) => openWebLink(url));

// Downloads a SoundCloud track's audio stream to a file.
// The account (acct) opens access to private/Go+ tracks; the raw stream
// fetches further down stay unauthenticated: they are already-signed URLs.
// IN-PROGRESS SoundCloud downloads (scId → AbortController): loading
// another track on the deck CANCELS the first (a 3 h set started by mistake)
const scAborts = new Map();
ipcMain.handle('sc-cancel', async (_e, scId) => {
  const ac = scAborts.get(String(scId));
  if (ac) ac.abort();
  return !!ac;
});

async function scDownloadToFile(scId, dest, acct = null, signal = null) {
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
          const segs = m3u8.split('\n').map(l => l.trim()).filter(l => l && !l.startsWith('#'));
          if (!segs.length) throw new Error('Empty stream playlist');
          const parts = [];
          for (const seg of segs) parts.push(await getBin(seg, 'Segment'));
          buf = Buffer.concat(parts);
        }
        if (!buf || buf.length < 2048) throw new Error('Empty stream');
        await fsp.writeFile(dest, buf);
        // "Preview" track: SoundCloud only serves 30 s when the account
        // lacks the rights. We FLAG it and record it in the cache —
        // otherwise the preview was replayed forever, even after
        // connecting the subscribed account.
        return {
          dest,
          bytes: buf.length,
          full: !track.snipped,
          warning: track.snipped
            ? '30s preview: connect the subscribed SoundCloud account for the full track'
            : null
        };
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

// Downloads the track into the local cache (for playback) — the rest of
// the pipeline (decoding, BPM) is identical to local files.
// accountIdx: the account the track comes from (its own Go+/private tracks).
// Identity of the account that filled the cache: if the subscribed account
// is finally connected, a cached 30 s preview MUST be re-downloaded instead
// of being replayed forever.
function scAcctKey(acct) {
  return acct && acct.token ? `u:${acct.name || 'sans-nom'}` : 'anonyme';
}

// Path of a SoundCloud track already cached IN FULL (otherwise null) — to
// analyze its key in the background without downloading anything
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

ipcMain.handle('sc-fetch-track', async (_e, scId, accountIdx) => {
  try {
    const dir = path.join(app.getPath('userData'), 'sc-cache');
    await fsp.mkdir(dir, { recursive: true });
    const dest = path.join(dir, `${scId}.mp3`);
    const meta = path.join(dir, `${scId}.json`);
    const acct = scAcctOrDefault(accountIdx);
    const key = scAcctKey(acct);
    // The cache is reused only if it is PROVEN complete, or if it comes from
    // the SAME account. A file without a metadata file comes from a version
    // that couldn't detect previews: re-download it once — this is the
    // automatic purge of previews already on disk.
    try {
      const st = await fsp.stat(dest);
      const m = JSON.parse(await fsp.readFile(meta, 'utf8'));
      if (st.size > 0 && (m.full === true || m.acct === key)) {
        return { ok: true, path: dest, full: m.full !== false, warning: m.warning || null };
      }
    } catch { /* not cached, preview, or cache from an older version */ }
    const ac = new AbortController();
    scAborts.set(String(scId), ac);
    let r;
    try {
      r = await scTry(() => scDownloadToFile(scId, dest, acct, ac.signal));
    } finally {
      if (scAborts.get(String(scId)) === ac) scAborts.delete(String(scId));
    }
    if (ac.signal.aborted) return { ok: false, cancelled: true, error: 'Loading cancelled' };
    try {
      await fsp.writeFile(meta, JSON.stringify({
        full: r.full, bytes: r.bytes, acct: key, at: Date.now(), warning: r.warning || null
      }));
    } catch { /* metadata not written: will re-download, harmless */ }
    return { ok: true, path: dest, full: r.full, warning: r.warning || null };
  } catch (err) {
    const cancelled = /cancelled|abort/i.test(String(err && (err.name + err.message)));
    return { ok: false, cancelled, error: cancelled ? 'Loading cancelled' : String(err.message || err) };
  }
});

// Downloads a track PERMANENTLY into Music\TurboMix (for playlists) —
// accountIdx: account that owns the track (token for private/Go+ tracks)
ipcMain.handle('sc-download-to', async (_e, scId, baseName, accountIdx) => {
  try {
    const dir = path.join(app.getPath('music'), 'TurboMix');
    await fsp.mkdir(dir, { recursive: true });
    const clean = String(baseName || scId).replace(/[<>:"/\\|?*\x00-\x1F]/g, '_').trim().slice(0, 120) || String(scId);
    const dest = path.join(dir, `${clean}.mp3`);
    try {
      const st = await fsp.stat(dest);
      if (st.size > 0) return { ok: true, path: dest };
    } catch { /* not downloaded yet */ }
    // Already in the playback cache? Copy it — BUT only if it is the
    // WHOLE track: we don't want to export a 30 s preview into the
    // user's music collection.
    const cdir = path.join(app.getPath('userData'), 'sc-cache');
    const cached = path.join(cdir, `${scId}.mp3`);
    try {
      const st = await fsp.stat(cached);
      const m = JSON.parse(await fsp.readFile(path.join(cdir, `${scId}.json`), 'utf8'));
      if (st.size > 0 && m.full === true) {
        await fsp.copyFile(cached, dest);
        return { ok: true, path: dest };
      }
    } catch { /* not cached, or a preview: download properly */ }
    const r = await scTry(() => scDownloadToFile(scId, dest, scAcctOrDefault(accountIdx)));
    return { ok: true, path: dest, full: r.full, warning: r.warning || null };
  } catch (err) {
    return { ok: false, error: String(err.message || err) };
  }
});
