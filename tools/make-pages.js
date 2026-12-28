// Writes native/app/src/phone/pages.inc, the pages served to the phones, from
// src/remote.html (console) and src/guest.html (audience). build-app.js runs it
// before every build: the file only changes when a page does.
'use strict';

const fs = require('fs');
const path = require('path');

const ROOT = path.join(__dirname, '..');
const TO = path.join(ROOT, 'native', 'app', 'src', 'phone', 'pages.inc');
const PAGES = [['kRemotePage', 'remote.html'], ['kGuestPage', 'guest.html']];
const LITERAL_MAX = 65000; // bytes MSVC accepts in one string, once its lines are joined

function makePages() {
  const quote = (s) => JSON.stringify(s).replace(/\?\?/g, '?\\?');
  const blocks = PAGES.map(([name, file]) => {
    const html = fs.readFileSync(path.join(ROOT, 'src', file), 'utf8').replace(/\r\n/g, '\n');
    if (Buffer.byteLength(html) > LITERAL_MAX) throw new Error(`${file}: too long for one string literal`);
    const lines = html.split('\n').map((line, i, all) => quote(i < all.length - 1 ? `${line}\n` : line));
    return `constexpr std::string_view ${name} =\n${lines.filter((l) => l !== '""').join('\n')};\n`;
  });
  const text = `// Made by tools/make-pages.js from src/remote.html and src/guest.html: do not edit.\n${blocks.join('\n')}`;
  if (fs.existsSync(TO) && fs.readFileSync(TO, 'utf8') === text) return false;
  fs.writeFileSync(TO, text);
  return true;
}

module.exports = { makePages };
if (require.main === module) console.log(makePages() ? `Written: ${path.relative(ROOT, TO)}` : 'Up to date');
