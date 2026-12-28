// References of the track analysis (owner: analysis), computed by Chromium
// with the original JavaScript functions: detectBPM and alignImportedGrid
// (bpm.js), detectKey (key.js) and computeBandPeaks (waveform.js), on the
// synthetic tracks of signals.js. Output in <out> (default
// native/engine/goldens/analysis), see page.js.
//
// Silent by construction: OfflineAudioContext only, hidden window, muted, no
// audio device, no network (every non-file request is blocked), its own
// userData folder inside the git-ignored goldens folder (never OpenMix's), no
// port. It exits on its own (hard time-out 300 s); never kill it by name or by
// path (electron.exe is the same file as OpenMix's).
//
//   (without ELECTRON_RUN_AS_NODE in the environment)
//   node_modules/electron/dist/electron.exe native/engine/tests/analysis/goldens/make_analysis_goldens.js
//       [--out native/engine/goldens/analysis] [--only <substring>]
// Then run the analysis tests with OM_GOLDEN_DIR=native/engine/goldens.
const { app, BrowserWindow, ipcMain, session } = require('electron');
const fs = require('fs');
const path = require('path');
const { pathToFileURL } = require('url');

const args = process.argv.slice(1);
const outIdx = args.indexOf('--out');
const onlyIdx = args.indexOf('--only');
const repoRoot = path.resolve(__dirname, '..', '..', '..', '..', '..');
const goldens = path.join(repoRoot, 'native', 'engine', 'goldens');
const outDir = path.resolve(outIdx >= 0 && args[outIdx + 1] ? args[outIdx + 1] : path.join(goldens, 'analysis'));
const only = onlyIdx >= 0 && args[onlyIdx + 1] ? args[onlyIdx + 1] : '';

// Never touch OpenMix's profile, cache or single-instance lock.
const profile = path.join(goldens, '.profile-analysis');
fs.mkdirSync(profile, { recursive: true });
app.setPath('userData', profile);
app.disableHardwareAcceleration();
app.commandLine.appendSwitch('mute-audio');

const hardStop = setTimeout(() => {
  console.error('make_analysis_goldens: time-out, exiting');
  app.exit(3);
}, 300000);

ipcMain.on('log', (_e, msg) => console.log(msg));
ipcMain.on('done', (_e, res) => {
  clearTimeout(hardStop);
  if (res && res.ok) {
    console.log(`make_analysis_goldens: ${res.cases} case(s) written to ${outDir}`);
    app.exit(0);
  } else {
    console.error(`make_analysis_goldens: FAILED: ${res && res.error}`);
    app.exit(1);
  }
});

app.whenReady().then(() => {
  session.defaultSession.webRequest.onBeforeRequest({ urls: ['<all_urls>'] }, (d, cb) => {
    cb({ cancel: !(d.url.startsWith('file:') || d.url.startsWith('devtools:')) });
  });
  fs.mkdirSync(outDir, { recursive: true });
  const win = new BrowserWindow({
    show: false,
    webPreferences: { nodeIntegration: true, contextIsolation: false, backgroundThrottling: false }
  });
  win.webContents.setAudioMuted(true);
  const page = pathToFileURL(path.join(__dirname, 'page.html'));
  page.searchParams.set('out', outDir);
  page.searchParams.set('root', repoRoot);
  if (only) page.searchParams.set('only', only);
  win.loadURL(page.href);
  win.webContents.on('render-process-gone', (_e, d) => {
    console.error(`make_analysis_goldens: renderer gone (${d.reason})`);
    app.exit(4);
  });
});

app.on('window-all-closed', () => app.exit(1));
