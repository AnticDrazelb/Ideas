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

  // ---- ⏯: a tap plays and pauses, a hold brings up the options
  const playing0 = X.sim_playing();
  press(BTN.PLAY);
  check('tapping ⏯ pauses (on letting go)', X.sim_playing() !== playing0 && where().np === 1, `${playing0} -> ${X.sim_playing()}`);
  press(BTN.PLAY);
  check('and plays again', X.sim_playing() === playing0);
  const song = str(X.sim_title());
  press(BTN.PLAY, 700);
  let w = where();
  check('holding ⏯ in Now Playing brings up the options for the song', w.view === 'Options' && w.label === 'Play Next' && w.np === 0, JSON.stringify(w));
  check('without pausing it', X.sim_playing() === playing0);
  press(BTN.MENU); run(500);
  check('MENU goes back to Now Playing', where().np === 1, JSON.stringify(where()));
  X.sim_button(BTN.HOLD, 1); run(100);
  press(BTN.PLAY, 900);
  X.sim_button(BTN.HOLD, 0); run(300);
  check('nothing with the hold switch on', where().np === 1 && X.sim_playing() === playing0, JSON.stringify(where()));

  // ---- Play Next and Add to Up Next
  press(BTN.MENU); run(400);
  while (where().view !== 'Orbit') { press(BTN.MENU); run(400); }
  X.sim_wheel_step(-40); run(300); X.sim_wheel_step(4 * 2); run(400);       // Albums (with the card above)
  press(BTN.NEXT); run(600);
  X.sim_wheel_step(4 * 5); run(600);                                       // the 6th album
  const albumName = where().label;
  press(BTN.NEXT); run(600);
  X.sim_wheel_step(4 * 2); run(400);                                       // its 3rd song
  const pick = where().label;
  const q0 = X.sim_queue(), p0 = X.sim_pos();
  press(BTN.PLAY, 700);
  w = where();
  check('holding ⏯ on a song in a list: its options', w.view === 'Options' && w.np === 0, JSON.stringify(w));
  press(BTN.NEXT); run(600);                                               // Play Next
  check('Play Next adds it without interrupting', X.sim_queue() === q0 + 1 && str(X.sim_title()) === song && X.sim_pos() === p0,
        `${q0} -> ${X.sim_queue()}, ${song} -> ${str(X.sim_title())}`);
  check('and goes back to the list', where().view === albumName && where().label === pick, JSON.stringify(where()));
  press(BTN.MENU); run(600);                                               // the albums
  press(BTN.PLAY, 700);
  check('holding ⏯ on an album: its options', where().view === 'Options', JSON.stringify(where()));
  X.sim_wheel_step(4); run(300);
  check('Add to Up Next is second', where().label === 'Add to Up Next', JSON.stringify(where()));
  press(BTN.NEXT); run(600);
  const added = X.sim_queue() - q0 - 1;
  check('Add to Up Next adds the album', added >= 5, `${added} songs`);
  press(BTN.MENU); run(500);
  X.sim_wheel_step(-40); run(500);
  check('back home, the card is on top', where().label === 'Now Playing', JSON.stringify(where()));
  press(BTN.NEXT); run(500);                                               // Now Playing
  press(BTN.NEXT); run(500);
  check('the song picked to play next plays next', str(X.sim_title()) === pick, str(X.sim_title()));
  press(BTN.NEXT); run(500);
  const t2 = str(X.sim_title());
  check('then the album added to Up Next, from its first song', t2 !== pick && t2 !== song, t2);

  // ---- Go to Album
  press(BTN.PLAY, 700);
  for (let i = 0; i < 8 && where().label !== 'Go to Album'; i++) { X.sim_wheel_step(4); run(250); }
  check('Go to Album is among the options for the playing song', where().label === 'Go to Album', JSON.stringify(where()));
  press(BTN.NEXT); run(700);
  w = where();
  check('which opens its album at that song', w.view === albumName && w.label === t2 && w.np === 0, JSON.stringify(w));

  // ---- the sleep timer
  press(BTN.PLAY, 700);
  for (let i = 0; i < 8 && where().label !== 'Sleep Timer'; i++) { X.sim_wheel_step(4); run(250); }
  press(BTN.NEXT); run(600);
  check('Sleep Timer opens its choices', where().view === 'Sleep Timer' && where().label === '0', JSON.stringify(where()));
  X.sim_wheel_step(4); run(300); press(BTN.NEXT); run(600);
  check('15 minutes sets it, and goes back', X.sim_sleep() > 14 * 60 && X.sim_sleep() <= 15 * 60 && where().view === albumName,
        `${X.sim_sleep()} s, ${JSON.stringify(where())}`);
  now += 15 * 60 * 1000; run(200);
  check('when it runs out the iPod switches off, music stopped', X.sim_off() === 1 && !X.sim_playing(), `off=${X.sim_off()}`);
  press(BTN.MENU); run(300);
  check('a button wakes it', X.sim_off() === 0, `off=${X.sim_off()}`);
  press(BTN.PLAY, 700);
  for (let i = 0; i < 8 && where().label !== 'Switch Off'; i++) { X.sim_wheel_step(4); run(250); }
  press(BTN.NEXT); run(300);
  check('Switch Off switches it off', X.sim_off() === 1, `off=${X.sim_off()}`);
  press(BTN.NEXT); run(300);

  // ---- settings
  while (where().view !== 'Orbit') { press(BTN.MENU); run(400); }
  X.sim_wheel_step(4 * 10); run(500);
  while (where().label !== 'Settings') { X.sim_wheel_step(-4); run(250); }
  press(BTN.NEXT); run(600);
  for (let i = 0; i < 8 && where().label !== 'Wheel clicks'; i++) { X.sim_wheel_step(4); run(250); }
  press(BTN.NEXT); run(300);
  check('settings are kept: wheel clicks off', (X.sim_prefs() & 0x110) === 0x100, X.sim_prefs().toString(16));
  press(BTN.NEXT); run(300);
  X.sim_wheel_step(8); run(300);
  check('Open at power-on is a setting', where().label === 'Open at power-on', JSON.stringify(where()));
  press(BTN.NEXT); run(300);
  check('and switches on', X.sim_autostart() === 1);
  press(BTN.NEXT); run(300);
  check('and off', X.sim_autostart() === 0);

  // ---- deleting, in a library with extra copies of some songs
  {
    const { instance: I2 } = await WebAssembly.instantiate(bytes, { env: { js_click: () => {} } });
    const Y = I2.exports;
    const s2 = p => { const m = new Uint8Array(Y.memory.buffer); let e = p; while (m[e]) e++; return Buffer.from(m.slice(p, e)).toString(); };
    let t = 1000;
    const r2 = ms => { for (let k = 0; k < ms; k += 16) { t += 16; Y.sim_frame(t); } };
    const w2 = () => { const [view, row, label, np] = s2(Y.sim_where()).split('|'); return { view, row: +row, label, np: +np }; };
    const p2 = (b, ms = 100) => { Y.sim_button(b, 1); r2(ms); Y.sim_button(b, 0); r2(300); };
    const home = () => { for (let i = 0; i < 8 && w2().view !== 'Orbit'; i++) { p2(BTN.MENU); r2(300); } };
    const go = label => { for (let i = 0; i < 40 && w2().label !== label; i++) { Y.sim_wheel_step(4); r2(200); } return w2().label === label; };
    Y.sim_init_with(1); r2(500);
    const n0 = Y.sim_tracks();
    go('Settings'); p2(BTN.NEXT); r2(600);
    go('Remove duplicates'); p2(BTN.NEXT); r2(600);
    let v = w2();
    check('Remove duplicates lists the extra copies', v.view === 'Duplicates' && v.label === 'Delete', JSON.stringify(v));
    p2(BTN.NEXT); r2(600);
    v = w2();
    check('and asks first, Cancel to hand', v.view === 'Delete' && v.label === 'Cancel', JSON.stringify(v));
    p2(BTN.NEXT); r2(600);
    check('Cancel deletes nothing', Y.sim_tracks() === n0 && w2().view === 'Duplicates', JSON.stringify(w2()));
    p2(BTN.NEXT); r2(600); Y.sim_wheel_step(4); r2(300); p2(BTN.NEXT); r2(600);
    v = w2();
    check('Delete takes all the extra copies at once', Y.sim_tracks() === n0 - 4 && Y.sim_copies() === 0, `${n0} -> ${Y.sim_tracks()}, copies left ${Y.sim_copies()}`);
    check('and the originals stay', v.view === 'Settings', JSON.stringify(v));
    p2(BTN.NEXT); r2(300);
    go('Remove duplicates'); p2(BTN.NEXT); r2(600);
    check('after which there are none', w2().view === 'Settings', JSON.stringify(w2()));

    // a song from an album
    home(); Y.sim_wheel_step(-40); r2(300); go('Albums'); p2(BTN.NEXT); r2(600);
    const albums0 = Y.sim_albums();
    p2(BTN.NEXT); r2(600);
    const alb = w2().view;
    Y.sim_wheel_step(4); r2(300);
    const doomed = w2().label;
    Y.sim_wheel_step(4); r2(300);
    const after = w2().label;
    Y.sim_wheel_step(-4); r2(300);
    p2(BTN.PLAY, 700);
    go('Delete Song…');
    check('Delete Song… is among a song\'s options', w2().label === 'Delete Song…', JSON.stringify(w2()));
    p2(BTN.NEXT); r2(600); Y.sim_wheel_step(4); r2(300); p2(BTN.NEXT); r2(800);
    v = w2();
    check('deleting a song leaves its album, on the song after it', v.view === alb && v.label === after && Y.sim_tracks() === n0 - 5,
          `${doomed}: ${JSON.stringify(v)}`);

    // a whole album, while one of its songs plays
    p2(BTN.NEXT); r2(800);                                            // play it
    p2(BTN.MENU); r2(400); p2(BTN.MENU); r2(600);                     // the albums
    p2(BTN.PLAY, 700);
    go('Delete Album…');
    check('Delete Album… is among an album\'s options', w2().label === 'Delete Album…', JSON.stringify(w2()));
    p2(BTN.NEXT); r2(600); Y.sim_wheel_step(4); r2(300); p2(BTN.NEXT); r2(800);
    v = w2();
    check('deleting an album takes it off the albums', Y.sim_albums() === albums0 - 1 && v.view === 'Albums' && v.label !== alb, JSON.stringify(v));
    r2(3000);
    check('and its music stops', !Y.sim_playing(), `playing=${Y.sim_playing()}`);

    // an artist's last album, from the artist's albums
    home(); Y.sim_wheel_step(-40); r2(300); go('Artists'); p2(BTN.NEXT); r2(600);
    for (let i = 0; i < 12; i++) {                                       // an artist with one album
      p2(BTN.NEXT); r2(600);
      if (w2().view !== 'Artists' && Y.sim_albums() && (() => { Y.sim_wheel_step(4); r2(300); const one = w2().row === 0; return one; })()) break;
      p2(BTN.MENU); r2(500); Y.sim_wheel_step(4); r2(300);
    }
    const artist = w2().view;
    p2(BTN.PLAY, 700); go('Delete Album…'); p2(BTN.NEXT); r2(600); Y.sim_wheel_step(4); r2(300); p2(BTN.NEXT); r2(800);
    v = w2();
    check('deleting an artist\'s last album goes back to Artists, without them', v.view === 'Artists' && v.label !== artist, `${artist}: ${JSON.stringify(v)}`);
  }

  console.log(failed ? `${failed} failed` : 'all passed');
  process.exit(failed ? 1 : 0);
})();
