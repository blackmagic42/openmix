// Builds the installer of the native application: dist/OpenMix-Setup-<version>.exe
//   node tools/build-installer.js               builds OpenMix.exe first (tools/build-app.js)
//   node tools/build-installer.js --no-build    with the OpenMix.exe already there
//   node tools/build-installer.js --trial DIR   DIR/OpenMix-Setup-trial.exe, which installs in DIR
//                                               only: to try it without touching this PC
// Needs NSIS 3 (https://nsis.sourceforge.io), or the one electron-builder has
// already downloaded; downloads nothing. The version is the one of
// native/app/CMakeLists.txt. The result is not signed: see docs/SIGNING.md.
const { execFileSync } = require('child_process');
const crypto = require('crypto');
const fs = require('fs');
const path = require('path');

const root = path.join(__dirname, '..');
const appDir = path.join(root, 'native', 'app');
const program = path.join(appDir, 'build', 'Release', 'OpenMix.exe');
const textsDir = path.join(appDir, 'build', 'setup-texts');

const args = process.argv.slice(2);
const at = args.indexOf('--trial');
const trial = at >= 0 ? path.resolve(args[at + 1] || '') : null;

function findNsis() {
  const places = (process.env.PATH || '').split(path.delimiter);
  places.push(path.join(process.env['ProgramFiles(x86)'] || 'C:\\Program Files (x86)', 'NSIS'));
  const cache = path.join(process.env.LOCALAPPDATA || '', 'electron-builder', 'Cache', 'nsis');
  try {
    for (const dir of fs.readdirSync(cache).sort().reverse()) if (/^nsis-\d/.test(dir)) places.push(path.join(cache, dir));
  } catch {
    /* electron-builder was never run here */
  }
  const found = places.map((dir) => path.join(dir, 'makensis.exe')).find((file) => fs.existsSync(file));
  if (!found) throw new Error('makensis.exe not found: install NSIS 3 from https://nsis.sourceforge.io');
  return found;
}

function versionOf(cmakeLists) {
  const m = /project\(openmix_app VERSION (\d+\.\d+\.\d+)/.exec(fs.readFileSync(cmakeLists, 'utf8'));
  if (!m) throw new Error(`no version in ${cmakeLists}`);
  return m[1];
}

// The version written in the program by its build.
function versionIn(exe) {
  const data = fs.readFileSync(exe);
  const key = Buffer.from('ProductVersion\0', 'utf16le');
  const from = data.lastIndexOf(key);
  if (from < 0) return '';
  const text = data.subarray(from + key.length, from + key.length + 40).toString('utf16le');
  return (/^\0*([\d.]+)/.exec(text) || [])[1] || '';
}

// Notices for Notepad: it opens .txt files, and reads accents right with a mark at the start.
function writeText(name, text) {
  const plain = text.replace(/\r\n/g, '\n')
    .replace(/^#+ (.*)$/gm, (_, title) => `${title}\n${'-'.repeat(title.length)}`)
    .replace(/\*\*|`/g, '')
    .replace(/(^|[\s(])\*(\S[^*\n]*)\*/gm, '$1$2')
    .replace(/^_(.*)_$/gm, '$1');
  fs.writeFileSync(path.join(textsDir, name), '\ufeff' + plain.replace(/\n/g, '\r\n'));
}

function main() {
  const version = versionOf(path.join(appDir, 'CMakeLists.txt'));
  const nsis = findNsis();
  if (!args.includes('--no-build')) execFileSync(process.execPath, [path.join(__dirname, 'build-app.js')], { cwd: root, stdio: 'inherit' });
  if (!fs.existsSync(program)) throw new Error('OpenMix.exe is missing: node tools/build-app.js');
  if (versionIn(program) !== version) throw new Error(`OpenMix.exe is version ${versionIn(program) || '?'}, not ${version}: build it again`);

  fs.mkdirSync(textsDir, { recursive: true });
  const legal = (name) => fs.readFileSync(path.join(appDir, 'legal', name), 'utf8');
  writeText('LICENSE.txt', fs.readFileSync(path.join(root, 'LICENSE'), 'utf8'));
  writeText('THIRD_PARTY_NOTICES.txt', legal('THIRD_PARTY_NOTICES.txt'));
  writeText('PRIVACY.en.txt', legal('PRIVACY.en.md'));
  writeText('PRIVACY.fr.txt', legal('PRIVACY.fr.md'));

  const out = trial ? path.join(trial, 'OpenMix-Setup-trial.exe') : path.join(root, 'dist', `OpenMix-Setup-${version}.exe`);
  fs.mkdirSync(path.dirname(out), { recursive: true });
  const defined = { VERSION: version, PROGRAM: program, TEXTS: textsDir, OUT: out };
  if (trial) defined.TRIAL = trial;
  execFileSync(nsis, ['/V2', '/WX', '/INPUTCHARSET', 'UTF8', ...Object.entries(defined).map(([k, v]) => `/D${k}=${v}`),
    path.join(appDir, 'installer', 'OpenMix.nsi')], { cwd: root, stdio: 'inherit' });

  const data = fs.readFileSync(out);
  console.log(`${path.relative(root, out)}  ${(data.length / 1e6).toFixed(1)} MB`);
  console.log(`sha256 ${crypto.createHash('sha256').update(data).digest('hex')}`);
}

try {
  main();
} catch (e) {
  console.error(e && e.message ? e.message : String(e));
  process.exitCode = 1;
}
