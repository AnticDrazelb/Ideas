// Drives the simulator through its main screens and saves the LCD at 3x.
// usage: node tools/shots.js <outdir>
const { chromium } = require('playwright');
const path = require('path'), fs = require('fs');
const out = process.argv[2] || path.join(__dirname, '../build/shots');
fs.mkdirSync(out, { recursive: true });

(async () => {
  const b = await chromium.launch();
  const p = await b.newPage({ viewport: { width: 1100, height: 900 } });
  const errs = [];
  p.on('pageerror', e => errs.push(String(e)));
  p.on('console', m => { if (m.type() === 'error') errs.push(m.text()); });
  await p.goto('file://' + path.join(__dirname, '../index.html'));
  await p.waitForFunction(() => window.orbit);
  await p.evaluate(() => { window.orbit.sim_clock(9, 41); });
  const wait = ms => p.waitForTimeout(ms);
  const key = async (k, n = 1, gap = 90) => { for (let i = 0; i < n; i++) { await p.keyboard.press(k); await wait(gap); } };
  const shot = async name => {
    const url = await p.evaluate(() => {
      const src = document.getElementById('lcd'), c = document.createElement('canvas');
      c.width = 528; c.height = 396; const x = c.getContext('2d');
      x.imageSmoothingEnabled = false; x.drawImage(src, 0, 0, 528, 396);
      return c.toDataURL('image/png');
    });
    fs.writeFileSync(path.join(out, name + '.png'), Buffer.from(url.split(',')[1], 'base64'));
  };
  const step = s => p.evaluate(n => window.orbit.sim_wheel_step(n), s);
  // where the UI is: [screen title, selected row, its label, Now Playing open]
  const where = () => p.evaluate(() => {
    const X = window.orbit, at = X.sim_where(), m = new Uint8Array(X.memory.buffer);
    let end = at; while (m[end]) end++;
    const s = new TextDecoder().decode(m.subarray(at, end)).split('|');
    return [s[0], +s[1], s[2], +s[3]];
  });
  // turn the wheel to the row with this label (a list of at most `max` rows)
  const go = async (label, max = 40) => {
    let w = await where();
    for (let i = 0; i < max && w[1] > 0 && w[2] !== label; i++) { await step(-4); await wait(60); w = await where(); }
    for (let i = 0; i < max && w[2] !== label; i++) { await step(4); await wait(60); w = await where(); }
    if (w[2] !== label) throw new Error(`no row "${label}" on ${w[0]} (at "${w[2]}")`);
    await wait(350);
  };
  const open = async label => { await go(label); await key('Enter'); await wait(700); };
  const holdPlay = async () => { await p.keyboard.down(' '); await wait(700); await p.keyboard.up(' '); await wait(600); };
  const home = async () => { for (let i = 0; i < 6 && (await where())[0] !== 'Orbit'; i++) { await key('Escape'); await wait(500); } };

  await wait(500); await shot('01-home');
  await go('Albums'); await key('Enter'); await wait(150); await shot('02-push-midflight');
  await wait(600); await shot('03-albums');
  await key('ArrowDown', 3, 140); await wait(80); await shot('04-albums-moving');
  await wait(600); await shot('05-albums-settled');
  await key('Enter'); await wait(700); await shot('06-tracks');
  await key('ArrowDown', 2); await wait(500);
  await key('Enter'); await wait(220); await shot('07-np-opening');
  await wait(900); await p.evaluate(() => window.orbit.sim_seek(83000)); await wait(100); await shot('08-now-playing');
  await step(10); await wait(200); await shot('09-volume');
  await wait(1800);
  await key('Enter'); await step(30); await wait(300); await shot('10-scrub');
  await key('Escape'); await wait(200);
  await key('Escape'); await wait(800); await shot('11-tracks-playing');
  await home(); await wait(400); await shot('12-home-card');
  await open('Songs'); await shot('13-songs');
  for (let i = 0; i < 14; i++) { await step(12); await wait(16); }
  await shot('14-songs-fastspin'); await wait(900); await shot('15-songs-scrolled');
  await home(); await open('Settings'); await shot('16-settings');
  await open('EQ'); await go('Like Beats'); await shot('17-eq');
  await key('Enter'); await wait(600); await key('Escape'); await wait(700);
  await go('Gramophone mode'); await shot('18-settings-eq-speaker');
  await home(); await open('Playlists'); await shot('19-playlists');
  await go('Top Rated'); await shot('19b-smart-playlists');
  await open('New Playlist…'); await shot('20-new-playlist');
  // typing a name: the ring is Done, then these, and says where it is by number
  const RING = '\u0001ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789&-\'';
  const ringTo = async i => {
    for (let n = 0; n < RING.length + 10; n++) {
      const w = await where(); if (w[1] === i) { await wait(250); return; }
      await step(w[1] < i ? 4 : -4); await wait(80);
    }
    throw new Error('ring');
  };
  for (const ch of 'GYM') { await ringTo(RING.indexOf(ch)); await key('Enter'); await wait(250); }
  await shot('21-naming'); await ringTo(0); await key('Enter'); await wait(900); await shot('22-new-playlist-empty');
  await home(); await open('Artists'); await shot('23-artists');
  // the wheel itself: drag a real circle, clockwise, about two-thirds of a turn
  const wb = await p.locator('#wheel').boundingBox();
  const cx = wb.x + wb.width / 2, cy = wb.y + wb.height / 2, R = wb.width * 0.38;
  await p.mouse.move(cx, cy - R); await p.mouse.down();
  for (let a = 0; a <= 240; a += 8) {
    const t = a * Math.PI / 180; await p.mouse.move(cx + R * Math.sin(t), cy - R * Math.cos(t)); await wait(20);
  }
  await p.mouse.up(); await wait(500); await shot('24-artists-wheel-drag');
  await key('Enter'); await wait(700); await shot('25-artist-albums');
  await key('Enter'); await wait(700); await go((await where())[2]);
  await holdPlay(); await shot('26-options');
  await open('Add to Playlist…'); await shot('27-add-to-playlist');
  await open('Gym'); await wait(400); await shot('28-added');
  // a tap on the MENU label is a button press, not a scroll
  await p.mouse.click(cx, cy - R); await wait(700); await shot('29-menu-tap');
  await home(); await go('Now Playing');
  await holdPlay(); await open('Up Next'); await shot('30-up-next');
  await p.keyboard.press('h'); await wait(450); await shot('31-hold');
  await p.keyboard.press('h'); await wait(600);
  await home(); await open('Songs'); await holdPlay(); await open('Rate Song…'); await shot('32-rate');
  await go('4'); await key('Enter'); await wait(300); await shot('33-rated');
  await home(); await open('Genres'); await shot('34-genres');
  await key('Enter'); await wait(700); await shot('35-genre');
  await home(); await open('Search');
  const typeCh = async i => { for (let k = 0; k < 60 && (await where())[1] !== i; k++) { await step((await where())[1] < i ? 4 : -4); await wait(120); } await key('Enter'); await wait(200); };
  await typeCh(18); await typeCh(1);
  await wait(400); await shot('36-search-typing');
  await typeCh(0); await wait(700); await shot('37-search-results');
  await go('Neon Rain'); await key('Enter'); await wait(900);
  await holdPlay(); await open('Lyrics'); await p.evaluate(() => window.orbit.sim_seek(15000)); await wait(700); await shot('38-lyrics');
  await key('Escape'); await wait(500); await key('Escape'); await wait(500);
  await home(); await open('Settings'); await go('Appearance'); await key('Enter'); await wait(600); await shot('39-light-settings');
  await home(); await wait(400); await shot('40-light-home');
  await open('Albums'); await key('Enter'); await wait(700); await shot('41-light-tracks');
  await p.screenshot({ path: path.join(out, '00-page.png') });
  console.log(errs.length ? 'ERRORS:\n' + errs.join('\n') : 'no console errors');
  await b.close();
})();
