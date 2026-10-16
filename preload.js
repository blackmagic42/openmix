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
  scanFolder: (dir) => ipcRenderer.invoke('scan-folder', dir),
  readFile: (p) => ipcRenderer.invoke('read-file', p),
  readCover: (src) => ipcRenderer.invoke('read-cover', src),
  cacheLoad: () => ipcRenderer.invoke('cache-load'),
  cacheSave: (o) => ipcRenderer.invoke('cache-save', o),
  cacheSaveSync: (o) => ipcRenderer.sendSync('cache-save-sync', o),
  rbGrids: () => ipcRenderer.invoke('rb-grids'),
  // acctIdx: index of the SoundCloud account to use (b2b) — absent = account 0
  scResolve: (url, acctIdx) => ipcRenderer.invoke('sc-resolve', url, acctIdx),
  scFetchTrack: (scId, acctIdx) => ipcRenderer.invoke('sc-fetch-track', scId, acctIdx),
  scDownloadTo: (scId, name, acctIdx) => ipcRenderer.invoke('sc-download-to', scId, name, acctIdx),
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
  scRemoveAccount: (acctIdx) => ipcRenderer.invoke('sc-remove-account', acctIdx),
  scStatus: () => ipcRenderer.invoke('sc-status'),
  scMyPlaylists: (acctIdx) => ipcRenderer.invoke('sc-my-playlists', acctIdx),
  scMyLikes: (acctIdx) => ipcRenderer.invoke('sc-my-likes', acctIdx),
  scSearch: (q, acctIdx) => ipcRenderer.invoke('sc-search', q, acctIdx),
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
  vstSetEnabled: (on) => ipcRenderer.invoke('vst-set-enabled', on),
  // restarts OpenMix (the page saves its state first); the decks come back
  appRestart: () => ipcRenderer.invoke('app-restart'),
  ytLogout: () => ipcRenderer.invoke('yt-logout'),
  ytAccount: () => ipcRenderer.invoke('yt-account'),
  dlInfo: () => ipcRenderer.invoke('dl-info'),
  dlMkdir: (rel, parent) => ipcRenderer.invoke('dl-mkdir', rel, parent),
  dlMoveDir: (src, destDir) => ipcRenderer.invoke('dl-move-dir', src, destDir),
  dlRename: (p, name) => ipcRenderer.invoke('dl-rename', p, name),
  dlTrash: (p) => ipcRenderer.invoke('dl-trash', p),
  // path of a file dragged from Windows Explorer
  pathForFile: (f) => { try { return webUtils.getPathForFile(f) || ''; } catch { return ''; } },
  dlChooseRoot: () => ipcRenderer.invoke('dl-choose-root'),
  dlPlace: (file, destDir) => ipcRenderer.invoke('dl-place', file, destDir),
  onYtdlpProgress: (cb) => ipcRenderer.on('ytdlp-progress', (_e, d) => cb(d))
};

// Only OpenMix's own page, a local file, gets the bridge. The window can't
// navigate anywhere else, and main.js answers no other page anyway.
if (location.protocol === 'file:') contextBridge.exposeInMainWorld('api', api);
