// Builds the native application (native/app): engine + interface, no Electron.
//   node tools/build-app.js              native/app/build/Release/OpenMix.exe
//   node tools/build-app.js --shot       plus openmix_shot.exe (draws the interface in a PNG)
//   node tools/build-app.js --tests      plus the tests of the application, run by ctest
// Options: --only <target> (that target only), --config Debug|Release,
// --jobs N (default 4), --no-vst (without the VST3 host).
// Needs Visual Studio 2022 (C++ workload) and CMake >= 3.25; downloads nothing.
// Same rules as tools/build-engine.js: below-normal priority (the PC is shared)
// and one native build at a time (native/engine/.build.lock).
const { execFileSync } = require('child_process');
const fs = require('fs');
const os = require('os');
const path = require('path');

const root = path.join(__dirname, '..');
const appDir = path.join(root, 'native', 'app');
const buildDir = path.join(appDir, 'build');
const sdkDir = path.join(root, 'native', 'vst3sdk');
const lockPath = path.join(root, 'native', 'engine', '.build.lock');

const { makeStrings } = require('./make-strings');
const { makePages } = require('./make-pages');

const args = process.argv.slice(2);
const has = (f) => args.includes(f);
const opt = (name, def) => {
  const i = args.indexOf(name);
  return i >= 0 && i + 1 < args.length ? args[i + 1] : def;
};
const config = opt('--config', 'Release');
const jobs = String(Math.max(1, Number(opt('--jobs', 4)) || 4));
const only = opt('--only', null);

function pidAlive(pid) {
  try {
    process.kill(pid, 0);
    return true;
  } catch (e) {
    return e.code === 'EPERM';
  }
}

function takeLock() {
  const deadline = Date.now() + 30 * 60 * 1000;
  for (;;) {
    try {
      fs.writeFileSync(lockPath, JSON.stringify({ pid: process.pid, what: 'app', since: new Date().toISOString() }), { flag: 'wx' });
      return;
    } catch (e) {
      if (e.code !== 'EEXIST') throw e;
    }
    let holder = null;
    try {
      holder = JSON.parse(fs.readFileSync(lockPath, 'utf8'));
    } catch {
      /* being written: retry */
    }
    if (holder && !pidAlive(holder.pid)) {
      try { fs.unlinkSync(lockPath); } catch { /* raced */ }
      continue;
    }
    if (Date.now() > deadline) {
      console.error('Another native build is still running: gave up after 30 minutes.');
      process.exit(3);
    }
    Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 2000);
  }
}
function releaseLock() {
  try {
    if (JSON.parse(fs.readFileSync(lockPath, 'utf8')).pid === process.pid) fs.unlinkSync(lockPath);
  } catch {
    /* nothing to release */
  }
}

function run(cmd, cmdArgs) {
  execFileSync(cmd, cmdArgs, { cwd: root, stdio: 'inherit' });
}

try {
  os.setPriority(0, os.constants.priority.PRIORITY_BELOW_NORMAL);
} catch {
  /* not allowed: keep the default priority */
}

const withVst = !has('--no-vst') && fs.existsSync(path.join(sdkDir, 'public.sdk', 'source', 'vst', 'hosting', 'module.h'));
takeLock();
process.on('exit', releaseLock);
process.on('SIGINT', () => process.exit(130));
try {
  makeStrings();
  makePages();
  // Configured again only when an option or the list of the sources changed
  // (cmake itself notices changed CMakeLists, but MSBuild sees a new file one build late).
  const sources = ['src', 'tests', 'res'].flatMap((dir) => fs.readdirSync(path.join(appDir, dir), { recursive: true }));
  const wanted = `${withVst} ${has('--tests')} ${sources.filter((f) => /\.\w+$/.test(f)).sort().join(' ')}`;
  const stamp = path.join(buildDir, '.options');
  let configured = '';
  try { configured = fs.readFileSync(stamp, 'utf8'); } catch { /* first build */ }
  if (configured !== wanted) {
    run('cmake', ['-S', appDir, '-B', buildDir, '-G', 'Visual Studio 17 2022', '-A', 'x64',
      `-DOM_WITH_VST=${withVst ? 'ON' : 'OFF'}`, `-DOM_APP_TESTS=${has('--tests') ? 'ON' : 'OFF'}`]);
    fs.writeFileSync(stamp, wanted);
  }
  const targets = only ? [only] : [];
  if (!only) {
    if (fs.existsSync(path.join(appDir, 'src', 'main.cpp'))) targets.push('OpenMix');
    if (has('--shot')) targets.push('openmix_shot');
    if (has('--tests')) targets.push('om_test_app');
  }
  run('cmake', ['--build', buildDir, '--config', config, '--parallel', jobs, '--target', ...targets,
    '--', '/nologo', '/v:m', '/clp:NoSummary']);
  if (has('--tests')) run('ctest', ['--test-dir', buildDir, '-C', config, '--output-on-failure']);
  console.log(`Built (${config}): ${targets.join(', ')}`);
} catch (e) {
  console.error(e && e.message ? e.message : String(e));
  process.exitCode = 1;
}
