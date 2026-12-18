// Tests of ORBIT's core input rules, run on the browser build (build/orbit.wasm),
// which is the same C as on the iPod. Rockbox's simulator can't do these: it
// has no touch wheel, only scroll clicks, so the real wheel's path (absolute
// positions from a thumb, with all its wobble) is driven from here.
//
//     node tools/coretest.js        (after tools/build.sh)
const fs = require('fs'), path = require('path');
const BTN = { MENU: 1, PLAY: 2, PREV: 4, NEXT: 8, SELECT: 16, HOLD: 32 };

(async () => {
  let clicks = 0;
  const bytes = fs.readFileSync(path.join(__dirname, '..', 'build', 'orbit.wasm'));
  const { instance } = await WebAssembly.instantiate(bytes, { env: { js_click: () => clicks++ } });
  const X = instance.exports;
  const str = p => { const m = new Uint8Array(X.memory.buffer); let e = p; while (m[e]) e++; return Buffer.from(m.slice(p, e)).toString(); };
  let now = 1000;
  const run = ms => { for (let t = 0; t < ms; t += 16) { now += 16; X.sim_frame(now); } };
  const where = () => { const [view, row, label, np] = str(X.sim_where()).split('|'); return { view, row: +row, label, np: +np }; };
  const press = (b, ms = 100) => { X.sim_button(b, 1); run(ms); X.sim_button(b, 0); run(300); };
  // a thumb on the wheel: positions over time, then lifted
  const touch = (positions, gap = 30) => { for (const p of positions) { X.sim_wheel_touch(((p % 96) + 96) % 96); run(gap); } X.sim_wheel_touch(-1); run(300); };

  let failed = 0;
  const check = (what, ok, detail) => { console.log(`  ${ok ? 'PASS' : 'FAIL'}  ${what}${detail !== undefined ? '  (' + detail + ')' : ''}`); if (!ok) failed++; };

  X.sim_init(); run(500);
  // into an album and play its 2nd song (⏭ opens in lists)
  X.sim_wheel_step(4); run(400);                 // Albums
  press(BTN.NEXT); run(500);
  check('⏭ opens in lists', where().view === 'Albums', JSON.stringify(where()));
  press(BTN.NEXT); run(500);
  const album = where().view;
  check('⏭ opens an album', album !== 'Albums', album);
  press(BTN.PREV); run(500);
  check('⏮ goes back in lists', where().view === 'Albums', JSON.stringify(where()));
  press(BTN.NEXT); run(500);
  X.sim_wheel_step(4); run(300);
  press(BTN.NEXT); run(800);
  check('picking a song opens Now Playing straight away', where().np === 1, JSON.stringify(where()));
  const v0 = X.sim_volume(); clicks = 0;

  // ---- the volume
  touch([20, 21, 20, 19, 21, 20, 20, 22, 21]);
  check('a thumb resting on the wheel leaves the volume alone', X.sim_volume() === v0 && clicks === 0, `${v0} -> ${X.sim_volume()}, ${clicks} clicks`);
  touch([40, 41, 42, 43, 44]);
  check('brushing it (less than a notch) leaves it alone', X.sim_volume() === v0, `${v0} -> ${X.sim_volume()}`);
  touch([60, 62, 64]); touch([64, 66, 68]);
  check('nor do small touches add up', X.sim_volume() === v0, `${v0} -> ${X.sim_volume()}`);
  X.sim_button(BTN.PLAY, 1); touch([10, 13, 16, 19, 22]); X.sim_button(BTN.PLAY, 0); run(100);
  touch([22, 25, 28]);                            // still sliding as the button comes up
  check('the wobble of pressing a button leaves it alone', X.sim_volume() === v0, `${v0} -> ${X.sim_volume()}`);
  press(BTN.PLAY);                               // (that press paused: play again)
  clicks = 0;
  touch([0, 3, 6, 9, 12, 15, 18]);
  check('a deliberate turn changes it a notch per 1/16 turn', X.sim_volume() === v0 + 3 * 4 && clicks === 3, `${v0} -> ${X.sim_volume()}, ${clicks} clicks`);
  touch([18, 15, 12, 9, 6]);
  check('and back (two notches)', X.sim_volume() === v0 + 4, `${X.sim_volume()}`);

  // ---- the place in the song
  const title = str(X.sim_title());
  let e0 = X.sim_elapsed();
  press(BTN.SELECT); run(3000);                  // scrub mode, wheel untouched, times out
  let e1 = X.sim_elapsed();
  check('an accidental centre press doesn\'t move the song', e1 >= e0 + 3000 && e1 < e0 + 3800, `${e0} -> ${e1}`);
  e0 = X.sim_elapsed();
  press(BTN.SELECT); touch([30, 31, 30]); run(3000);
  e1 = X.sim_elapsed();
  check('nor with a thumb resting on the wheel', e1 >= e0 + 3000 && e1 < e0 + 4200, `${e0} -> ${e1}`);
  press(BTN.SELECT); touch([0, 6, 12, 18, 24]); press(BTN.SELECT);
  e1 = X.sim_elapsed();
  check('scrubbing with the wheel moves it, a notch at a time', e1 > e0 + 10000, `${e0} -> ${e1}`);
  e0 = X.sim_elapsed();
  press(BTN.NEXT, 2000);
  e1 = X.sim_elapsed();
  check('holding ⏭ fast-forwards the same song', str(X.sim_title()) === title && e1 > e0 + 8000, `${e0} -> ${e1}`);
  e0 = X.sim_elapsed();
  press(BTN.PREV, 1500);
  e1 = X.sim_elapsed();
  check('holding ⏮ rewinds it', str(X.sim_title()) === title && e1 < e0, `${e0} -> ${e1}`);
  // the hold switch going on while ⏭ is held: nothing jumps, nothing sticks
  e0 = X.sim_elapsed();
  X.sim_button(BTN.NEXT, 1); run(1500);
  X.sim_button(BTN.HOLD, 1); run(100); X.sim_button(BTN.NEXT, 0); run(300);
  X.sim_button(BTN.HOLD, 0); run(300);
  e1 = X.sim_elapsed();
  check('hold switched on mid-seek: the song plays on where it was', str(X.sim_title()) === title
        && e1 >= e0 + 1500 && e1 < e0 + 2600, `${e0} -> ${e1}`);
  e0 = X.sim_elapsed();
  press(BTN.SELECT); touch([0, 6, 12, 18]); press(BTN.SELECT);
  e1 = X.sim_elapsed();
  check('and scrubbing still works after', e1 > e0 + 6000, `${e0} -> ${e1}`);
  press(BTN.NEXT);
  check('tapping ⏭ plays the next song', str(X.sim_title()) !== title, `${title} -> ${str(X.sim_title())}`);
  press(BTN.MENU); run(500);
  check('MENU closes Now Playing', where().np === 0, JSON.stringify(where()));

  // ---- getting back to it
  press(BTN.MENU); press(BTN.MENU); run(500);
  const h = where();
  check('the home screen leads with what\'s playing', h.view === 'Orbit' && h.label === 'Now Playing', JSON.stringify(h));
  press(BTN.NEXT); run(500);
  check('which opens Now Playing', where().np === 1, JSON.stringify(where()));
  press(BTN.MENU); run(500);
  X.sim_wheel_step(4 * 4); run(500);
  check('Shuffle All is on the home screen', where().label === 'Shuffle All', JSON.stringify(where()));
  press(BTN.NEXT); run(300);
  check('and opens Now Playing at once', where().np === 1, JSON.stringify(where()));

  console.log(failed ? `${failed} failed` : 'all passed');
  process.exit(failed ? 1 : 0);
})();
