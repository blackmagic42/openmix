// Writes native/app/src/model/strings.inc, the sentences of the C++ interface,
// from src/js/i18n.js. build-app.js runs it before every build: the file only
// changes when a sentence does.
'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = path.join(__dirname, '..');
const FROM = path.join(ROOT, 'src', 'js', 'i18n.js');
const TO = path.join(ROOT, 'native', 'app', 'src', 'model', 'strings.inc');

function makeStrings() {
  const src = fs.readFileSync(FROM, 'utf8');
  const start = src.indexOf('const DICTIONARIES = ');
  const end = src.indexOf('const STORAGE_KEY');
  if (start < 0 || end < start) throw new Error('i18n.js: dictionaries not found');
  const { fr, en } = new Function(`${src.slice(start, end)}; return DICTIONARIES;`)();
  const keys = [...new Set([...Object.keys(fr), ...Object.keys(en)])].sort((a, b) => (a < b ? -1 : a > b ? 1 : 0));
  const quote = (s) => JSON.stringify(s).replace(/\?\?/g, '?\\?');
  const lines = keys.map((k) => `{${quote(k)}, ${quote(fr[k] ?? en[k])}, ${quote(en[k] ?? fr[k])}},`);
  const text = `// Made by tools/make-strings.js from src/js/i18n.js: do not edit. Key, French, English.\n${lines.join('\n')}\n`;
  if (fs.existsSync(TO) && fs.readFileSync(TO, 'utf8') === text) return false;
  fs.writeFileSync(TO, text);
  return true;
}

module.exports = { makeStrings };
if (require.main === module) console.log(makeStrings() ? `Written: ${path.relative(ROOT, TO)}` : 'Up to date');
