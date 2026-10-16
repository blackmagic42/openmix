// Builds the native VST3 host (native/vsthost) for the Electron in use.
//   npm run build:vst
// Needs: Windows, Visual Studio 2022 with the C++ workload, CMake, git.
// The Steinberg VST3 SDK (MIT license) is fetched into native/vst3sdk the
// first time (only the parts needed for hosting), at PINNED COMMITS: git
// checks every object it receives against them. A copy of the same commits
// fetched another way (archives) is accepted only if its files match the
// SHA-256 digests recorded below. Anything else stops the build with what to
// do about it.
//   OPENMIX_NO_VST=1     skips it (no Visual Studio): OpenMix then runs
//                        without VST3 plugins (build/afterPack.js accepts
//                        an installer without the host only with it too).
//   --print-digests      prints the digests of native/vst3sdk as it is (to
//                        record them when moving to a new SDK version: from
//                        a clean git checkout of the new pinned commits).
const { execFileSync } = require('child_process');
const crypto = require('crypto');
const fs = require('fs');
const path = require('path');

const root = path.join(__dirname, '..');
const sdk = path.join(root, 'native', 'vst3sdk');
const nodeFile = path.join(root, 'native', 'vsthost', 'build', 'Release', 'openmix_vsthost.node');
const SDK_URL = 'https://github.com/steinbergmedia/vst3sdk.git';
const SDK_TAG = 'v3.8.1_build_84';
const SDK_COMMIT = '3cdf9ca5d1f5b1b21e0a86832aa4abe55607bd96';
// The submodules the build uses: the commits SDK_COMMIT points to, the files
// the build reads, and the SHA-256 digest of those files (contentDigest())
const SUBMODULES = {
  base: {
    commit: 'fcf9da0bd27a16f7f03773a3a39822f28f5c8477',
    scope: ['.'],
    digest: 'a46f6c8d7205d7335b3471d0d3cb3dba7db2ee8efe06c409d6acfb4cbd7ee8ef'
  },
  cmake: {
    commit: '054c9143cbb8d47fc4694e473f2ee3b4d951a8f5',
    scope: ['.'],
    digest: '1ff963db934b3686ea14745f4ee4756c6d90dde22b85982b2d5bce2a33cde713'
  },
  pluginterfaces: {
    commit: '4f547e8e102b47de4a8b8aaf343c73b700786372',
    scope: ['.'],
    digest: '8381bb118c9e71097269eb0f6fe45fca39f915257eb82a189c489687fdf21a32'
  },
  'public.sdk': {
    commit: '586dc5e6c8012c3e4b01c79389375cbe96bdb1da',
    scope: ['source', 'samples/vst-hosting', 'samples/vst-utilities', 'LICENSE.txt'],
    digest: '1ec744454243d934df7b51f13784b4878dc0839def7b422fad022336d7058904'
  }
};
// What the build compiles or configures, checked before starting it
const REQUIRED = [
  'CMakeLists.txt',
  'LICENSE.txt',
  'cmake/modules/SMTG_VST3_SDK.cmake',
  'cmake/modules/SMTG_PlatformToolset.cmake',
  'base/source/fobject.cpp',
  'pluginterfaces/base/funknown.h',
  'public.sdk/source/vst/hosting/module.h',
  'public.sdk/source/vst/hosting/module_win32.cpp',
  'public.sdk/source/vst/hosting/plugprovider.cpp',
  'public.sdk/source/vst/moduleinfo/moduleinfoparser.cpp',
  'public.sdk/source/common/memorystream.cpp',
  'public.sdk/samples/vst-hosting/CMakeLists.txt',
  'public.sdk/samples/vst-utilities/CMakeLists.txt'
];
const AGAIN = 'Delete the native/vst3sdk folder and run npm run build:vst again.';

function fail(msg) {
  console.error(`\nbuild:vst failed: ${msg}`);
  process.exit(1);
}

function run(cmd, args, cwd) {
  console.log(`> ${cmd} ${args.join(' ')}`);
  // (no shell: the paths contain spaces — "Program Files", "Turbo mix")
  execFileSync(cmd, args, { cwd, stdio: 'inherit' });
}

function git(args, cwd) {
  return execFileSync('git', args, { cwd, encoding: 'utf8', stdio: ['ignore', 'pipe', 'pipe'] });
}

// Network git commands: a stalled transfer is abandoned and retried (slow
// or unstable connections). onFail: cleanup before giving up.
function gitNet(args, cwd, onFail) {
  const full = ['-c', 'http.lowSpeedLimit=1000', '-c', 'http.lowSpeedTime=60', ...args];
  for (let attempt = 1; ; attempt++) {
    try {
      run('git', full, cwd);
      return;
    } catch (err) {
      if (attempt >= 3) {
        if (onFail) onFail();
        fail(`git ${args.join(' ')} failed (${err.message}). Check the connection, then run npm run build:vst again.`);
      }
      console.log(`(attempt ${attempt} failed, retrying)`);
    }
  }
}

// SHA-256 over the sorted list of "relative path NUL sha256(content)" of the
// files in `scope` (git metadata and the .om-* markers of archive copies
// excluded). Text files count with LF line ends (as git stores them), so a
// checkout with core.autocrlf gives the same digest. A missing scope entry
// changes the digest too.
function contentDigest(dir, scope) {
  const content = (file) => {
    const data = fs.readFileSync(file);
    // binary = a NUL byte in the first 8000 bytes (git's own rule)
    if (data.subarray(0, 8000).includes(0)) return data;
    return Buffer.from(data.toString('latin1').replace(/\r\n/g, '\n'), 'latin1');
  };
  const files = [];
  const walk = (abs, rel) => {
    for (const e of fs.readdirSync(abs, { withFileTypes: true })) {
      if (e.name === '.git' || /^\.om-/.test(e.name)) continue;
      const r = rel ? `${rel}/${e.name}` : e.name;
      if (e.isDirectory()) walk(path.join(abs, e.name), r);
      else if (e.isFile()) files.push(r);
    }
  };
  const missing = [];
  for (const s of scope) {
    const abs = path.join(dir, s);
    if (!fs.existsSync(abs)) missing.push(s);
    else if (fs.statSync(abs).isDirectory()) walk(abs, s === '.' ? '' : s);
    else files.push(s);
  }
  files.sort();
  const h = crypto.createHash('sha256');
  for (const s of missing) h.update(`missing:${s}\n`);
  for (const r of files) {
    const fileHash = crypto.createHash('sha256').update(content(path.join(dir, r))).digest('hex');
    h.update(`${r}\0${fileHash}\n`);
  }
  return h.digest('hex');
}

function submoduleState(name) {
  const line = git(['submodule', 'status', '--', name], sdk).replace(/\r?\n$/, '');
  return { flag: line[0], sha: line.slice(1, 41) };
}

function ensureSubmodule(name, m, fresh) {
  const dir = path.join(sdk, name);
  let st = submoduleState(name);
  const empty = !fs.existsSync(dir) || fs.readdirSync(dir).length === 0;
  if (st.flag === '-' && !empty) {
    // a copy of the pinned commit fetched without git (archives)
    if (contentDigest(dir, m.scope) !== m.digest) {
      fail(`native/vst3sdk/${name} is not a git checkout and its files do not match the pinned SDK (${name} ${m.commit.slice(0, 12)}). ${AGAIN}`);
    }
    console.log(`VST3 SDK ${name}: files match the pinned digest (${m.commit.slice(0, 12)})`);
    return;
  }
  if (st.flag === '-' || st.flag === '+') {
    // (a first fetch that fails is removed, so the next run starts over)
    gitNet(['submodule', 'update', '--init', '--depth', '1', '--', name], sdk,
      fresh ? () => fs.rmSync(sdk, { recursive: true, force: true }) : null);
    st = submoduleState(name);
  }
  if (st.flag !== ' ' || st.sha !== m.commit) {
    fail(`native/vst3sdk/${name} is not at the pinned commit ${m.commit} (git submodule status: "${st.flag}${st.sha}"). ${AGAIN}`);
  }
  if (git(['status', '--porcelain'], dir).trim()) fail(`native/vst3sdk/${name} has local changes. ${AGAIN}`);
  console.log(`VST3 SDK ${name}: git checkout of ${m.commit.slice(0, 12)}`);
}

function ensureSdk() {
  let fresh = false;
  if (!fs.existsSync(sdk)) {
    // fetched by commit, not by tag: a moved tag cannot change what is built
    fresh = true;
    fs.mkdirSync(sdk, { recursive: true });
    run('git', ['init', '-q'], sdk);
    run('git', ['remote', 'add', 'origin', SDK_URL], sdk);
    gitNet(['fetch', '--depth', '1', 'origin', SDK_COMMIT], sdk, () => fs.rmSync(sdk, { recursive: true, force: true }));
    run('git', ['checkout', '-q', '--detach', 'FETCH_HEAD'], sdk);
  }
  // (its own .git: otherwise git would answer for the OpenMix repository)
  let head = '';
  try {
    if (!fs.existsSync(path.join(sdk, '.git'))) throw new Error('no .git');
    head = git(['rev-parse', 'HEAD'], sdk).trim();
  } catch {
    fail(`native/vst3sdk is not a git checkout of the VST3 SDK. ${AGAIN}`);
  }
  if (head !== SDK_COMMIT) fail(`native/vst3sdk is at commit ${head}, OpenMix needs ${SDK_COMMIT} (${SDK_TAG}). ${AGAIN}`);
  try {
    execFileSync('git', ['diff', '--quiet', 'HEAD', '--ignore-submodules=all', '--', '.'], { cwd: sdk, stdio: 'ignore' });
  } catch {
    fail(`native/vst3sdk has local changes. ${AGAIN}`);
  }
  for (const [name, m] of Object.entries(SUBMODULES)) {
    const link = git(['ls-tree', 'HEAD', name], sdk).split(/\s+/)[2];
    if (link !== m.commit) fail(`tools/build-vst.js pins ${name} at ${m.commit} but the SDK points to ${link}: update SUBMODULES.`);
    ensureSubmodule(name, m, fresh);
  }
  const missing = REQUIRED.filter((f) => !fs.existsSync(path.join(sdk, f)));
  if (missing.length) fail(`the VST3 SDK in native/vst3sdk is incomplete (missing ${missing.join(', ')}). ${AGAIN}`);
}

// Names of the DLLs a PE file imports (import table + delay-load table)
function peImports(file) {
  const b = fs.readFileSync(file);
  const pe = b.readUInt32LE(0x3c);
  if (b.toString('latin1', pe, pe + 4) !== 'PE\0\0') throw new Error(`${file} is not a PE file`);
  const nSections = b.readUInt16LE(pe + 6);
  const optSize = b.readUInt16LE(pe + 20);
  const opt = pe + 24;
  const dirs = opt + (b.readUInt16LE(opt) === 0x20b ? 112 : 96);
  const sections = [];
  for (let i = 0; i < nSections; i++) {
    const s = opt + optSize + i * 40;
    sections.push({ va: b.readUInt32LE(s + 12), size: Math.max(b.readUInt32LE(s + 8), b.readUInt32LE(s + 16)), raw: b.readUInt32LE(s + 20) });
  }
  const at = (rva) => {
    const s = sections.find((x) => rva >= x.va && rva < x.va + x.size);
    if (!s) throw new Error(`${file}: bad import table`);
    return rva - s.va + s.raw;
  };
  const cstr = (o) => b.toString('latin1', o, b.indexOf(0, o));
  const names = [];
  const imports = b.readUInt32LE(dirs + 8); // [1] 20-byte descriptors, name at +12
  if (imports) for (let o = at(imports); b.readUInt32LE(o + 12); o += 20) names.push(cstr(at(b.readUInt32LE(o + 12))));
  const delayed = b.readUInt32LE(dirs + 13 * 8); // [13] 32-byte descriptors, name at +4
  if (delayed) for (let o = at(delayed); b.readUInt32LE(o + 4); o += 32) names.push(cstr(at(b.readUInt32LE(o + 4))));
  return names;
}

if (process.platform !== 'win32') {
  console.log('The VST3 host is Windows-only for now: nothing to build.');
  process.exit(0);
}
if (process.env.OPENMIX_NO_VST === '1') {
  console.warn('!!! OPENMIX_NO_VST=1: the VST3 host is NOT built; this OpenMix will have no VST3 plugins.');
  process.exit(0);
}
if (process.argv.includes('--print-digests')) {
  for (const [name, m] of Object.entries(SUBMODULES)) console.log(`${name}: ${contentDigest(path.join(sdk, name), m.scope)}`);
  process.exit(0);
}

ensureSdk();
const electronVersion = require(path.join(root, 'node_modules', 'electron', 'package.json')).version;
run(process.execPath, [
  path.join(root, 'node_modules', 'cmake-js', 'bin', 'cmake-js'),
  'compile',
  '--directory', path.join(root, 'native', 'vsthost'),
  '--runtime', 'electron',
  '--runtime-version', electronVersion,
  '--arch', 'x64',
  '--config', 'Release'
], root);

if (!fs.existsSync(nodeFile)) fail('the build did not produce native/vsthost/build/Release/openmix_vsthost.node.');
// The installer ships no Visual C++ runtime: the module must not need one
const dlls = peImports(nodeFile);
const crt = dlls.filter((d) => /^(msvcp|vcruntime|concrt|vccorlib|ucrtbase|api-ms-win-crt-)/i.test(d));
if (crt.length) {
  fail(`openmix_vsthost.node needs the Visual C++ runtime (${crt.join(', ')}) instead of linking it statically. Delete native/vsthost/build and run npm run build:vst again.`);
}
console.log(`VST3 host built: native/vsthost/build/Release/openmix_vsthost.node (uses ${dlls.join(', ')})`);
