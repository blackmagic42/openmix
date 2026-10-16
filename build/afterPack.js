// electron-builder afterPack hook (package.json -> build.afterPack): release
// checks on the unpacked app, before the installer is compressed. Each one
// catches a mistake electron-builder lets through with a warning at most, so
// a broken release fails here instead of reaching users. It also turns off
// electron-builder's cache of the signed exe (see below).
'use strict';
const fs = require('fs');
const path = require('path');

const VST_HOST = ['app.asar.unpacked', 'native', 'vsthost', 'build', 'Release', 'openmix_vsthost.node'];

// OpenMix.exe handed to a child process as its Node.js runtime, the way
// yt-dlp used to get it: '--js-runtimes', `node:${process.execPath}`. Either
// the option followed by the exe path, or a node: runtime built from it
// (app.getPath('exe') is the same file).
const EXE_AS_RUNTIME = [
  /--js-runtimes[\s\S]{0,160}?(process\.execPath|getPath\(\s*['"`]exe['"`]\s*\))/,
  /node:\s*(\$\{\s*|['"`]\s*\+\s*)(process\.execPath|app\.getPath\(\s*['"`]exe['"`]\s*\))/
];

const read = (f) => { try { return fs.readFileSync(f, 'utf8'); } catch { return ''; } };

// The JavaScript that ships (build.files: main.js, preload.js, src/**)
function shippedJs(root) {
  const files = [path.join(root, 'main.js'), path.join(root, 'preload.js')];
  const walk = (dir) => {
    for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
      const p = path.join(dir, e.name);
      if (e.isDirectory()) walk(p);
      else if (/\.[cm]?js$/.test(e.name)) files.push(p);
    }
  };
  walk(path.join(root, 'src'));
  return files;
}

module.exports = async function afterPack(context) {
  // Never reuse a cached OpenMix.exe. With a signing certificate, outside CI,
  // electron-builder copies the exe signed by an earlier build (dist/.cache)
  // over the new one when the version, win options and certificate match.
  // Its cache key misses the app (it hashes dist/resources/app.asar, a path
  // that never exists) and build.electronFuses: the same version rebuilt
  // after a code change would ship the old exe, whose embedded ASAR hash no
  // longer matches app.asar, and the integrity fuse would stop OpenMix at
  // launch. The flag is read when the exe is signed, after this hook, in
  // this same process.
  process.env.ELECTRON_BUILDER_DISABLE_BUILD_CACHE = 'true';

  const { appOutDir, electronPlatformName, packager } = context;
  const config = packager.config;
  const resources = path.join(appOutDir, 'resources');
  const problems = [];

  // 1. Licence and privacy files: extraResources only warns when a source
  // file is missing, and the installer must carry these notices
  for (const r of [].concat(config.extraResources || [])) {
    const from = typeof r === 'string' ? r : r.from;
    const to = typeof r === 'string' ? r : (r.to || r.from);
    if (to && !/[*?{]/.test(to) && !fs.existsSync(path.join(resources, to))) {
      problems.push(`resources/${to} is missing: "${from}" does not exist (build.extraResources)`);
    }
  }

  // 2. The VST3 host: the .node is gitignored and a `files` entry that
  // matches nothing is skipped silently, so a build made without
  // `npm run build:vst` would ship with the VST buttons doing nothing.
  // OPENMIX_NO_VST=1 is the switch tools/build-vst.js reads too: one
  // variable builds the whole installer without VST3 inserts.
  if (electronPlatformName === 'win32') {
    if (fs.existsSync(path.join(resources, ...VST_HOST))) {
      // It compiles in Steinberg's VST 3 SDK (MIT): its notice must ship too
      if (!/Steinberg Media Technologies/.test(read(path.join(resources, 'THIRD_PARTY_NOTICES.txt')))) {
        problems.push('the VST3 host is packaged but THIRD_PARTY_NOTICES.txt has no Steinberg VST 3 SDK notice: run node tools/gen-notices.js');
      }
    } else if (process.env.OPENMIX_NO_VST === '1') {
      console.warn('  • OPENMIX_NO_VST=1: this build has NO VST3 host, plugin inserts will be unavailable');
    } else {
      problems.push(`the VST3 host is missing (resources/${VST_HOST.join('/')}): run "npm run build:vst" first, or set OPENMIX_NO_VST=1 (it skips npm run build:vst too) to build without VST3 inserts`);
    }
  }

  // 3. Fuses (build.electronFuses, flipped by electron-builder after this
  // hook). RunAsNode is off: nothing starts OpenMix.exe as Node any more
  // (yt-dlp no longer gets it as a JavaScript runtime, and nothing uses
  // child_process.fork). With it off, ELECTRON_RUN_AS_NODE is ignored and
  // OpenMix.exe started as a runtime opens a second OpenMix window instead:
  // the build fails on either leftover, the variable or the exe handed over
  // as a runtime.
  // GrantFileProtocolExtraPrivileges stays on: the UI, its ES modules, the
  // VST Worker and the AudioWorklets load from file://.
  // EnableCookieEncryption is one-way: never turn it back off, or installed
  // copies can no longer read their cookie stores.
  if (config.electronFuses && config.electronFuses.runAsNode === false) {
    for (const f of shippedJs(packager.projectDir)) {
      const rel = path.relative(packager.projectDir, f);
      // comments don't count (a note about the old use must not fail a build)
      const code = read(f).replace(/\/\*[\s\S]*?\*\//g, '').replace(/(^|[^:\\])\/\/.*$/gm, '$1');
      if (/ELECTRON_RUN_AS_NODE['"`]?\]?\s*[:=]\s*['"`]?(1|true)\b/.test(code)) {
        problems.push(`${rel} still sets ELECTRON_RUN_AS_NODE, but build.electronFuses.runAsNode is false`);
      }
      if (EXE_AS_RUNTIME.some((re) => re.test(code))) {
        problems.push(`${rel} still hands OpenMix.exe (process.execPath) to a child process as a Node.js runtime (--js-runtimes node:...), but build.electronFuses.runAsNode is false`);
      }
    }
  }

  if (problems.length) throw new Error(`OpenMix release checks failed:\n  - ${problems.join('\n  - ')}`);
};
