// Bakes build/orbit.wasm into the page so index.html is one file with no fetches.
const fs = require('fs'), path = require('path');
const root = path.join(__dirname, '..');
const wasm = fs.readFileSync(path.join(root, 'build/orbit.wasm')).toString('base64');
const film = fs.readFileSync(path.join(__dirname, 'demo.orbf')).toString('base64');
const html = fs.readFileSync(path.join(__dirname, 'shell.html'), 'utf8').replace('__WASM__', wasm).replace('__FILM__', film);
fs.writeFileSync(path.join(root, 'index.html'), html);
console.log('index.html ' + (html.length / 1024).toFixed(1) + ' KB');

// and the film converter, film.js inside it, for the repository and the installer
const filmjs = fs.readFileSync(path.join(__dirname, 'film.js'), 'utf8');
const page = fs.readFileSync(path.join(__dirname, 'film-shell.html'), 'utf8').replace('__FILMJS__', () => filmjs);
fs.writeFileSync(path.join(root, 'film.html'), page);
fs.writeFileSync(path.join(root, 'dist', 'orbit-installer', 'film.html'), page);
console.log('film.html ' + (page.length / 1024).toFixed(1) + ' KB');
