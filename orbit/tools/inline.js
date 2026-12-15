// Bakes build/orbit.wasm into the page so index.html is one file with no fetches.
const fs = require('fs'), path = require('path');
const root = path.join(__dirname, '..');
const wasm = fs.readFileSync(path.join(root, 'build/orbit.wasm')).toString('base64');
const html = fs.readFileSync(path.join(__dirname, 'shell.html'), 'utf8').replace('__WASM__', wasm);
fs.writeFileSync(path.join(root, 'index.html'), html);
console.log('index.html ' + (html.length / 1024).toFixed(1) + ' KB');
