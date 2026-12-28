// Generates THIRD_PARTY_NOTICES.txt: the licence notices of everything
// OpenMix ships but didn't write. MIT, ISC and BSD licences require their
// copyright notice to travel with every copy, the installer included.
//
//   node tools/gen-notices.js          -> regenerates THIRD_PARTY_NOTICES.txt
//                                         (npm run notices)
//   node tools/gen-notices.js --check  -> the same before a build (predist),
//                                         and says when the file was out of
//                                         date (commit it); in CI (the CI
//                                         variable set) an out-of-date file
//                                         fails the check instead
// Both exit with an error and leave the file untouched when the notices
// can't be trusted: a licence outside the allowlist below, packages
// missing from node_modules or not matching package-lock.json, or a VST 3
// SDK licence that changed. A broken checkout can't degrade the file.
//
// What is listed:
// - the PRODUCTION dependency tree as installed in node_modules: what
//   electron-builder packs into app.asar, plus the peer dependencies npm
//   installs with it (devDependencies are left out);
// - Electron, whose Chromium / Node.js / FFmpeg notices ship as
//   LICENSES.chromium.html next to OpenMix.exe;
// - the code compiled into the native VST3 host (Steinberg VST 3 SDK,
//   node-addon-api and the Node-API headers, cmake-js's delay-load hook);
// - the tools OpenMix can use but doesn't distribute (yt-dlp, Demucs).
// No dependencies, no network: run it after any dependency change and
// before `npm run dist`. The output only depends on the installed packages
// (checked against package-lock.json), tools/build-vst.js and this file —
// not on native/vst3sdk/ being there, nor on line endings — so every
// checkout generates the same THIRD_PARTY_NOTICES.txt.
const fs = require('fs');
const path = require('path');

const ROOT = path.join(__dirname, '..');
const OUT = path.join(ROOT, 'THIRD_PARTY_NOTICES.txt');
const EOL = '\r\n'; // read on Windows, often in Notepad
const CHECK = process.argv.includes('--check');
const IN_CI = !!process.env.CI && !/^(0|false)$/i.test(process.env.CI);

// Licences that are fine to bundle in OpenMix. Anything else is an
// error (predist stops), so a dependency update can't slip a copyleft or
// unknown licence into the installer unnoticed.
const ALLOWED = new Set(['MIT', 'ISC', 'BSD-2-Clause', 'BSD-3-Clause', '0BSD',
  'Apache-2.0', 'BlueOak-1.0.0', 'CC0-1.0', 'Unlicense', 'Python-2.0', 'Zlib']);

// Fallback copy of the VST 3 SDK licence (verbatim from the SDK's
// LICENSE.txt): native/vst3sdk/ is gitignored and only exists after
// `npm run build:vst`, but this notice must never go missing.
const VST3_SDK_LICENSE = `MIT License

Copyright (c) 2026, Steinberg Media Technologies GmbH

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.`;

const problems = [];
const readJson = (f) => JSON.parse(fs.readFileSync(f, 'utf8'));
const readText = (f) => { try { return fs.readFileSync(f, 'utf8'); } catch { return null; } };
const LOCK = (() => { try { return readJson(path.join(ROOT, 'package-lock.json')); } catch { return null; } })();
if (!LOCK || !LOCK.packages) problems.push('package-lock.json is missing or unreadable: node_modules can\'t be checked against it');
// One line-ending style, no BOM, plain spaces (the SDK's LICENSE.txt has
// no-break spaces), no trailing blanks
const clean = (s) => String(s).replace(/^\uFEFF/, '').replace(/\r\n?/g, '\n')
  .replace(/\u00A0/g, ' ').replace(/[ \t]+$/gm, '').trim();

// Node's module lookup: <dir>/node_modules/<name>, then each parent folder
// up to the project root (a nested version wins, like at runtime)
function resolvePkg(name, fromDir) {
  for (let dir = fromDir; ; dir = path.dirname(dir)) {
    const cand = path.join(dir, 'node_modules', name);
    if (fs.existsSync(path.join(cand, 'package.json'))) return cand;
    const rel = path.relative(ROOT, dir);
    if (rel === '' || rel.startsWith('..')) return null;
  }
}

// The production tree as npm installs it: the app's dependencies, then
// theirs, recursively, through regular, optional and peer dependencies.
// npm 7+ installs peers (the app's own too) and counts a production
// package's peers as production. electron-builder 26 packs only
// dependencies and optionalDependencies, so a package reached only as a
// peer may be listed without being shipped: an extra notice is harmless, a
// missing one isn't. Only a missing regular dependency is an error here:
// npm skips optional peers, and every peer with legacy-peer-deps;
// checkLock() reports a peer the lockfile expects.
function collect() {
  const found = new Map(); // real path -> package folder
  const queue = [ROOT];
  while (queue.length) {
    const dir = queue.shift();
    const pj = readJson(path.join(dir, 'package.json'));
    const optional = Object.keys(pj.optionalDependencies || {});
    // npm's precedence: optionalDependencies, then dependencies, then peers
    const required = new Set(Object.keys(pj.dependencies || {}).filter((n) => !optional.includes(n)));
    const names = new Set([...required, ...optional, ...Object.keys(pj.peerDependencies || {})]);
    for (const name of [...names].sort()) {
      const at = resolvePkg(name, dir);
      if (!at) {
        if (required.has(name)) problems.push(`${name} (needed by ${pj.name}) is not installed: run npm ci`);
        continue;
      }
      const real = fs.realpathSync(at);
      if (found.has(real)) continue;
      found.set(real, at);
      queue.push(at);
    }
  }
  return [...found.values()];
}

// node_modules must match package-lock.json, or the notices describe a
// different set of packages than a clean `npm ci` build would ship
function lockMismatch(dir) {
  if (!LOCK || !LOCK.packages) return;
  const rel = path.relative(ROOT, dir).split(path.sep).join('/');
  const entry = LOCK.packages[rel];
  const version = readJson(path.join(dir, 'package.json')).version;
  if (!entry || entry.version !== version) {
    problems.push(`${rel}@${version} does not match package-lock.json: run npm ci`);
  }
  return rel;
}
function checkLock(dirs) {
  if (!LOCK || !LOCK.packages) return;
  const seen = new Set(dirs.map(lockMismatch));
  for (const [rel, e] of Object.entries(LOCK.packages)) {
    if (rel && !e.dev && !e.devOptional && !e.optional && !e.link && !seen.has(rel)) {
      problems.push(`${rel} is in package-lock.json but not installed: run npm ci`);
    }
  }
}

// A build-time package whose code ships inside OpenMix (Electron, the
// headers and hook compiled into the VST3 host): it must be installed at
// the lockfile's version, or the notices would change from one checkout
// to the next
function buildPkg(name, fromDir = ROOT) {
  const dir = resolvePkg(name, fromDir);
  if (!dir) {
    problems.push(`${name} is not installed: run npm ci`);
    return null;
  }
  lockMismatch(dir);
  return { dir, version: readJson(path.join(dir, 'package.json')).version };
}

function licenseOf(pj) {
  let l = pj.license;
  if (l && typeof l === 'object') l = l.type;
  if (!l && Array.isArray(pj.licenses)) l = pj.licenses.map((x) => (x && x.type) || x).join(' OR ');
  return l ? String(l).trim() : 'UNKNOWN';
}

// SPDX expression: "(MIT OR Apache-2.0)" needs one allowed alternative,
// "MIT AND CC0-1.0" needs both. Brackets are solved innermost first, so
// "(MIT OR Apache-2.0) AND GPL-3.0-only" is refused; unbalanced brackets
// are refused too.
const flatAllowed = (s) => s.split(/\s+OR\s+/i)
  .some((alt) => alt.trim().split(/\s+AND\s+/i).every((id) => ALLOWED.has(id.trim())));
function allowed(expr) {
  let e = String(expr);
  for (let prev = null; e !== prev;) {
    prev = e;
    e = e.replace(/\(([^()]*)\)/g, (_, inner) => (flatAllowed(inner) ? ' MIT ' : ' NOASSERTION '));
  }
  return !/[()]/.test(e) && flatAllowed(e);
}

const LICENSE_FILE = /^(licen[cs]e|copying|notice)([-._].*)?$/i;
function licenseTexts(dir) {
  let files = [];
  try {
    files = fs.readdirSync(dir).filter((f) => LICENSE_FILE.test(f) && fs.statSync(path.join(dir, f)).isFile());
  } catch { /* unreadable folder */ }
  // LICENSE before NOTICE, then alphabetical
  files.sort((a, b) => (/^notice/i.test(a) - /^notice/i.test(b)) || a.localeCompare(b));
  return files.map((f) => clean(readText(path.join(dir, f)) || ''));
}

function homeOf(pj) {
  let r = pj.repository;
  if (r && typeof r === 'object') r = r.url;
  if (typeof r === 'string') {
    if (/^github:/.test(r) || /^[\w.-]+\/[\w.-]+$/.test(r)) r = `https://github.com/${r.replace(/^github:/, '')}`;
    r = r.replace(/^git\+/, '').replace(/^git:\/\//, 'https://').replace(/^ssh:\/\/git@/, 'https://').replace(/\.git$/, '');
    if (/^https?:\/\//.test(r)) return r;
  }
  return pj.homepage || null;
}

const authorOf = (pj) => (pj.author && typeof pj.author === 'object' ? pj.author.name : pj.author) || null;

// --- Data ---
const dirs = collect();
const npmPkgs = dirs.map((dir) => {
  const pj = readJson(path.join(dir, 'package.json'));
  const license = licenseOf(pj);
  if (!allowed(license)) problems.push(`${pj.name}@${pj.version}: licence "${license}" is not on the allowlist`);
  return { name: pj.name, version: pj.version, license, home: homeOf(pj), author: authorOf(pj), texts: licenseTexts(dir) };
}).sort((a, b) => a.name.localeCompare(b.name) || a.version.localeCompare(b.version, undefined, { numeric: true }));
checkLock(dirs);

const electron = buildPkg('electron');
const addonApi = buildPkg('node-addon-api');
const cmakeJs = buildPkg('cmake-js');
const napiHeaders = cmakeJs && buildPkg('node-api-headers', cmakeJs.dir); // cmake-js's own dependency
const ver = (p) => (p ? ` ${p.version}` : '');
// A build package's licence file(s), or a pointer when it isn't installed
const noticeOf = (p, fallback) => {
  const texts = p ? licenseTexts(p.dir) : [];
  return texts.length ? texts : [fallback];
};
const sdkTag = (/SDK_TAG\s*=\s*'([^']+)'/.exec(readText(path.join(ROOT, 'tools', 'build-vst.js')) || '') || [])[1] || null;
// The SDK's own copy when it has been fetched: it must match the built-in
// one, so the notice is the same with or without native/vst3sdk/
const sdkLicense = readText(path.join(ROOT, 'native', 'vst3sdk', 'LICENSE.txt'));
if (sdkLicense && clean(sdkLicense) !== clean(VST3_SDK_LICENSE)) {
  problems.push('native/vst3sdk/LICENSE.txt differs from VST3_SDK_LICENSE in tools/gen-notices.js: copy the new text there');
}
const sdkNotice = clean(sdkLicense || VST3_SDK_LICENSE);

const byLicense = {};
for (const p of npmPkgs) byLicense[p.license] = (byLicense[p.license] || 0) + 1;
const summary = Object.entries(byLicense).sort((a, b) => b[1] - a[1] || a[0].localeCompare(b[0]))
  .map(([l, n]) => `${n} ${l}`).join(', ');

// --- Text ---
const lines = [];
const out = (...l) => lines.push(...l);
const RULE = '-'.repeat(78);
const section = (title) => out('', '', title, '='.repeat(78));
const entry = (title, meta, texts) => {
  out('', RULE, title, RULE);
  meta.filter(Boolean).forEach((m) => out(m));
  texts.forEach((t) => out('', t));
};

out('OpenMix - third-party notices', '='.repeat(78), '',
  'OpenMix is free of charge; its own licence is in the LICENSE file. It is',
  'built on the projects listed below, whose licences require',
  'these notices to be included with every copy of OpenMix. Thank you to',
  'all of their authors.', '',
  'This file is generated by tools/gen-notices.js: do not edit it by hand.', '',
  'Contents',
  '  1. Electron, Chromium and Node.js',
  `  2. npm packages bundled with OpenMix (${npmPkgs.length})`,
  '  3. The native VST®3 plugin host (Steinberg VST 3 SDK, Node-API, cmake-js)',
  '  4. Tools OpenMix does not distribute (installed separately, on request)',
  '  5. Parts of OpenMix published under the MIT licence');

section('1. Electron, Chromium and Node.js');
entry(`Electron${ver(electron)} - https://www.electronjs.org - MIT`, [
  'OpenMix runs on Electron, which contains Chromium, Node.js, FFmpeg and many',
  'other components. Their licences (FFmpeg is under the LGPL 2.1) are listed',
  'in LICENSES.chromium.html, and Electron\'s own licence in',
  'LICENSE.electron.txt, both in the OpenMix installation folder next to',
  'OpenMix.exe.'
], noticeOf(electron, 'MIT - see LICENSE.electron.txt'));

section(`2. npm packages bundled with OpenMix (${npmPkgs.length}: ${summary})`);
for (const p of npmPkgs) {
  entry(`${p.name} ${p.version}`, [
    `License: ${p.license}`,
    p.home && `Source: ${p.home}`,
    !p.texts.length && `The package contains no licence file; its package.json declares the ${p.license} licence${p.author ? ` (author: ${p.author})` : ''}.`
  ], p.texts);
}

section('3. The native VST®3 plugin host (native/vsthost)');
out('The plugin host openmix_vsthost.node is compiled from OpenMix\'s own code,',
  'parts of the Steinberg VST 3 SDK, the node-addon-api and Node-API headers',
  'and the cmake-js delay-load hook. The SDK\'s moduleinfo parser includes',
  'json.h (https://github.com/sheredom/json.h), which is in the public domain.',
  'VST is a registered trademark of Steinberg Media Technologies GmbH.');
entry(`Steinberg VST 3 SDK${sdkTag ? ` (${sdkTag})` : ''} - https://github.com/steinbergmedia/vst3sdk - MIT`,
  [], [sdkNotice]);
entry(`node-addon-api${ver(addonApi)} - https://github.com/nodejs/node-addon-api - MIT`, [],
  noticeOf(addonApi, 'MIT - see https://github.com/nodejs/node-addon-api'));
entry(`node-api-headers${ver(napiHeaders)} - https://github.com/nodejs/node-api-headers - MIT`, [
  'The Node-API C headers, and the symbol list (.def) the host\'s import',
  'library is built from.'
], noticeOf(napiHeaders, 'MIT - see https://github.com/nodejs/node-api-headers'));
entry(`cmake-js${ver(cmakeJs)} - https://github.com/cmake-js/cmake-js - MIT`, [
  'Its Windows delay-load hook (lib/cpp/win_delay_load_hook.cc) is compiled',
  'into the plugin host.'
], noticeOf(cmakeJs, 'MIT - see https://github.com/cmake-js/cmake-js'));

section('4. Tools OpenMix does not distribute');
out('These are not part of the OpenMix installer. OpenMix uses them only once',
  'you have installed them, or asked OpenMix to; each has its own licence.');
entry('yt-dlp - https://github.com/yt-dlp/yt-dlp - The Unlicense (public domain)', [
  'Used for the optional downloads by link. OpenMix downloads the official',
  'yt-dlp executable from the project\'s GitHub releases into',
  '%APPDATA%\\Turbo Mix\\bin only when you ask it to. That standalone',
  'executable bundles Python and other libraries under their own licences,',
  'including GPLv3+ code, so the executable as a whole is under the GPLv3+:',
  'see the yt-dlp project.'
], []);
entry('Demucs - https://github.com/facebookresearch/demucs - MIT', [
  'Used for stem separation if you installed it yourself',
  '(py -m pip install demucs). The first time it runs, Demucs downloads its',
  'pretrained models from Meta\'s servers.'
], []);

section('5. Parts of OpenMix published under the MIT licence');
out('',
  'OpenMix was published under the MIT licence up to version 0.3.0, with the work',
  'of its contributors. That code keeps this notice:', '',
  'MIT License', '', 'Copyright (c) 2026 blackmagic42 and OpenMix contributors', '',
  'Permission is hereby granted, free of charge, to any person obtaining a copy',
  'of this software and associated documentation files (the "Software"), to deal',
  'in the Software without restriction, including without limitation the rights',
  'to use, copy, modify, merge, publish, distribute, sublicense, and/or sell',
  'copies of the Software, and to permit persons to whom the Software is',
  'furnished to do so, subject to the following conditions:',
  '',
  'The above copyright notice and this permission notice shall be included in all',
  'copies or substantial portions of the Software.',
  '',
  'THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR',
  'IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,',
  'FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE',
  'AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER',
  'LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,',
  'OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE',
  'SOFTWARE.');

out('', RULE, 'VST is a registered trademark of Steinberg Media Technologies GmbH.');

// --- Write (only when something changed, and only trustworthy notices) ---
// (the licence texts are multi-line strings: one EOL style everywhere).
// Line endings don't count as a change: a checkout with LF endings
// (macOS, Linux) must not see the file rewritten at every run.
const text = lines.join('\n').replace(/\n/g, EOL) + EOL;
const old = readText(OUT);
const changed = old === null || old.replace(/\r\n/g, '\n') !== text.replace(/\r\n/g, '\n');
const stale = old === null ? 'missing' : 'out of date';
// A CI build must ship the committed file, the one the README links to
if (CHECK && IN_CI && changed) problems.push(`${path.basename(OUT)} is ${stale}: run npm run notices and commit it`);
const write = changed && !problems.length;
if (write) fs.writeFileSync(OUT, text, 'utf8');
console.log(`${path.basename(OUT)}: ${npmPkgs.length} npm packages (${summary}), Electron,`
  + ` VST 3 SDK${sdkLicense ? '' : ' (built-in licence copy)'}, node-addon-api, node-api-headers,`
  + ` cmake-js - ${write ? 'written' : changed ? 'NOT written: fix the errors below' : 'unchanged'}`);
for (const p of problems) console.error(`error: ${p}`);
if (write && CHECK) console.warn(`${path.basename(OUT)} was ${stale} and has been regenerated: commit it`);
if (problems.length) process.exit(1);
