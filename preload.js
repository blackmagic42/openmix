const { contextBridge, ipcRenderer, webUtils } = require('electron');

// The window is sandboxed (except in VST3 mode): this file only uses
// contextBridge, ipcRenderer, webUtils and process.platform
const api = {
  // Used by the renderer for platform-specific adjustments
  // (e.g. leaving room for the native macOS buttons at the top left)
  platform: process.platform,
  pickFolder: () => ipcRenderer.invoke('pick-folder'),
  pickSamples: () => ipcRenderer.invoke('pick-samples'),
  pickXml: () => ipcRenderer.invoke('pick-xml'),
  // { files, truncated, max } (truncated: part of the folder was left out)
  scanFolder: (dir) => ipcRenderer.invoke('scan-folder', dir),
  readFile: (p) => ipcRenderer.invoke('read-file', p),
  readCover: (src) => ipcRenderer.invoke('read-cover', src),
  // the library; __loadError when it couldn't be read as it is (see
  // readJsonSafe in main.js)
  cacheLoad: () => ipcRenderer.invoke('cache-load'),
  // → true once on disk. opts.backup: its backup gets the same content
  cacheSave: (o, opts) => ipcRenderer.invoke('cache-save', o, opts),
  cacheSaveSync: (o, opts) => ipcRenderer.sendSync('cache-save-sync', o, opts),
  rbGrids: () => ipcRenderer.invoke('rb-grids'),
  // acct: the SoundCloud account to use (b2b) — its position in the list
  // (views on screen), its id (saved references) or 'legacy:<n>' (see
  // scAcctRef in library.js); absent = the PC owner's account
  scResolve: (url, acct) => ipcRenderer.invoke('sc-resolve', url, acct),
  scFetchTrack: (scId, acct) => ipcRenderer.invoke('sc-fetch-track', scId, acct),
  stemsSeparate: (p) => ipcRenderer.invoke('stems-separate', p),
  stemsInfo: () => ipcRenderer.invoke('stems-info'),
  scWaveform: (url) => ipcRenderer.invoke('sc-waveform', url),
  scCachedPath: (id) => ipcRenderer.invoke('sc-cached-path', id),
  scCancel: (id) => ipcRenderer.invoke('sc-cancel', id),
  // { ok, error, url, iface, candidates } — starts the server if needed
  remoteStart: () => ipcRenderer.invoke('remote-start'),
  // network the phone URL / guest QR code use (adapter name, null = automatic)
  remoteSetIface: (name) => ipcRenderer.invoke('remote-set-iface', name),
  openExternal: (url) => ipcRenderer.invoke('open-external', url),
  remoteState: (s) => ipcRenderer.send('remote-state', s),
  onRemoteCmd: (cb) => ipcRenderer.on('remote-cmd', (_e, d) => cb(d)),
  fsRoots: () => ipcRenderer.invoke('fs-roots'),
  fsList: (dir) => ipcRenderer.invoke('fs-list', dir),
  saveRecording: (data, name) => ipcRenderer.invoke('save-recording', data, name),
  exportPlaylist: (name, items) => ipcRenderer.invoke('export-playlist', name, items),
  scLogin: () => ipcRenderer.invoke('sc-login'),
  scRemoveAccount: (acct) => ipcRenderer.invoke('sc-remove-account', acct),
  // "This is my account": that account becomes the PC owner's (the one
  // used for whatever names no account)
  scSetOwner: (acct) => ipcRenderer.invoke('sc-set-owner', acct),
  // { connected, accounts: [{ id, name, expired, owner }] } — never a token
  scStatus: () => ipcRenderer.invoke('sc-status'),
  scMyPlaylists: (acct) => ipcRenderer.invoke('sc-my-playlists', acct),
  scMyLikes: (acct) => ipcRenderer.invoke('sc-my-likes', acct),
  scSearch: (q, acct) => ipcRenderer.invoke('sc-search', q, acct),
  remoteWave: (d, payload) => ipcRenderer.send('remote-wave', d, payload),
  remoteLib: (data) => ipcRenderer.send('remote-lib', data),
  guestGet: () => ipcRenderer.invoke('guest-get'),
  guestQr: (url) => ipcRenderer.invoke('guest-qr', url),
  guestClear: () => ipcRenderer.invoke('guest-clear'),
  onGuestReq: (cb) => ipcRenderer.on('guest-req', (_e, d) => cb(d)),
  takeRestoreOnce: () => ipcRenderer.invoke('take-restore-once'),
  ytdlpStatus: () => ipcRenderer.invoke('ytdlp-status'),
  ytdlpInstall: () => ipcRenderer.invoke('ytdlp-install'),
  ytdlpDownload: (url, id, destDir, opts) => ipcRenderer.invoke('ytdlp-download', url, id, destDir, opts),
  ytdlpCancel: (id) => ipcRenderer.invoke('ytdlp-cancel', id),
  ytdlpSearch: (q, n) => ipcRenderer.invoke('ytdlp-search', q, n),
  ytLogin: () => ipcRenderer.invoke('yt-login'),
  vstInfo: () => ipcRenderer.invoke('vst-info'),
  vstListFiles: () => ipcRenderer.invoke('vst-list-files'),
  vstAddFolder: () => ipcRenderer.invoke('vst-add-folder'),
  // VST3 mode (⚙): { supported, enabled (saved choice), active (this launch) }
  vstMode: () => ipcRenderer.invoke('vst-mode'),
  // texts: wording of main's confirmation when turning it on
  vstSetEnabled: (on, texts) => ipcRenderer.invoke('vst-set-enabled', on, texts),
  // restarts OpenMix to apply a VST3 mode change, and only then (the page
  // saves its state first); the decks come back
  appRestart: () => ipcRenderer.invoke('app-restart'),
  ytLogout: () => ipcRenderer.invoke('yt-logout'),
  // { signedIn, hasData, browser, browserCookies (true / false / null),
  // loginConsent }
  ytAccount: () => ipcRenderer.invoke('yt-account'),
  // answer of a consent dialog: route 'browser' (true / false) or 'login'
  // (true); null = ask again. Returns the new ytAccount state.
  ytSetConsent: (route, value) => ipcRenderer.invoke('yt-set-consent', route, value),
  dlInfo: () => ipcRenderer.invoke('dl-info'),
  dlMkdir: (rel, parent) => ipcRenderer.invoke('dl-mkdir', rel, parent),
  dlMoveDir: (src, destDir) => ipcRenderer.invoke('dl-move-dir', src, destDir),
  dlRename: (p, name) => ipcRenderer.invoke('dl-rename', p, name),
  dlTrash: (p) => ipcRenderer.invoke('dl-trash', p),
  // path of a file dragged from Windows Explorer
  pathForFile: (f) => { try { return webUtils.getPathForFile(f) || ''; } catch { return ''; } },
  dlChooseRoot: () => ipcRenderer.invoke('dl-choose-root'),
  dlPlace: (file, destDir) => ipcRenderer.invoke('dl-place', file, destDir),
  onYtdlpProgress: (cb) => ipcRenderer.on('ytdlp-progress', (_e, d) => cb(d)),
  // --- ⚙ Privacy & data (see main.js) ---
  // sizes (bytes) and counts: library, settings, scCache, stems, browser,
  // logs, accounts
  dataUsage: () => ipcRenderer.invoke('data-usage'),
  // kind: 'sc-cache' | 'stems' | 'signins' → { ok, freed? }
  dataClear: (kind) => ipcRenderer.invoke('data-clear', kind),
  dataSetStemsCap: (gb) => ipcRenderer.invoke('data-set-stems-cap', gb),
  // texts: { title, detail, ok, cancel } of main's own confirmation →
  // { ok, relaunch } — then the page clears its storage and calls
  // dataWipeRestart
  dataWipeAll: (texts) => ipcRenderer.invoke('data-wipe-all', texts),
  dataWipeRestart: () => ipcRenderer.invoke('data-wipe-restart'),
  // → { missing: [paths whose folder is there but not the file], unknown }
  pathsCheck: (list) => ipcRenderer.invoke('paths-check', list),
  // length (s) from the file's headers, or null
  mediaDuration: (p) => ipcRenderer.invoke('media-duration', p)
};

// --- OpenMix native engine (native/engine/SPEC.md §6.5): additive block ---
const omEngine = {
  info: () => ipcRenderer.invoke('engine-info'),
  connect: () => ipcRenderer.invoke('engine-connect'),
  kill: () => ipcRenderer.invoke('engine-kill'),
  onExit: (cb) => ipcRenderer.on('engine-exit', (_e, d) => cb(d)),
  vstScan: (files) => ipcRenderer.invoke('engine-vst-scan', files),
  saveRecording: (path, name) => ipcRenderer.invoke('engine-save-recording', path, name),
  revealFile: (path) => ipcRenderer.invoke('engine-reveal-file', path),
  shadowDecode: (job) => ipcRenderer.invoke('engine-shadow-decode', job),
  wavEnvelope: (job) => ipcRenderer.invoke('engine-wav-envelope', job),
  loadFile: (request) => ipcRenderer.invoke('engine-load-file', request),
  analyseFile: (request) => ipcRenderer.invoke('engine-analyse-file', request),
  memoryInfo: () => process.getProcessMemoryInfo()   // renderer RAM KPI (§17.8)
};

// Only OpenMix's own page, a local file, gets the bridges. The window can't
// navigate anywhere else, and main.js answers no other page anyway.
if (location.protocol === 'file:') {
  contextBridge.exposeInMainWorld('api', api);
  contextBridge.exposeInMainWorld('omEngine', omEngine);
  ipcRenderer.on('engine-ports', (e) => window.postMessage('openmix-engine-ports', '*', e.ports));
}
