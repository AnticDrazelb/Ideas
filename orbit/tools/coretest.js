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
  check('the home screen starts with Playlists', where().label === 'Playlists', JSON.stringify(where()));
  // into an album and play its 2nd song (⏭ opens in lists)
  X.sim_wheel_step(8); run(400);                 // Albums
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
  X.sim_wheel_step(4 * 10); run(500);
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
  clicks = 0;
  X.sim_button(BTN.PLAY, 1); run(460);
  const before = clicks; run(60);
  const at = clicks; run(180);
  const after = clicks; X.sim_button(BTN.PLAY, 0); run(300);
  let w = where();
  check('holding ⏯ in Now Playing brings up the options, Up Next first', w.view === 'Options' && w.label === 'Up Next' && w.np === 0, JSON.stringify(w));
  check('the hold taking is felt: a click at half a second, then another', before === 0 && at === 1 && after === 2, `${before}, ${at}, ${after}`);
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
  X.sim_wheel_step(-40); run(300); X.sim_wheel_step(4 * 3); run(400);       // Albums (with the card above)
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
  X.sim_wheel_step(4 * 20); run(500);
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
    check('and its songs off the playlists they were on', Y.sim_playlist_size(2) === 7, `Road Trip has ${Y.sim_playlist_size(2)}`);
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

  // ---- playlists, Up Next, the EQ and the speaker, in a fresh library
  {
    const { instance: I3 } = await WebAssembly.instantiate(bytes, { env: { js_click: () => {} } });
    const Z = I3.exports;
    const s3 = p => { const m = new Uint8Array(Z.memory.buffer); let e = p; while (m[e]) e++; return Buffer.from(m.slice(p, e)).toString(); };
    let t = 1000;
    const r3 = ms => { for (let k = 0; k < ms; k += 16) { t += 16; Z.sim_frame(t); } };
    const w3 = () => { const [view, row, label, np] = s3(Z.sim_where()).split('|'); return { view, row: +row, label, np: +np }; };
    const p3 = (b, ms = 100) => { Z.sim_button(b, 1); r3(ms); Z.sim_button(b, 0); r3(300); };
    const home = () => { if (w3().np) { p3(BTN.MENU); r3(400); } for (let i = 0; i < 9 && w3().view !== 'Orbit'; i++) { p3(BTN.MENU); r3(300); } Z.sim_wheel_step(-60); r3(300); };
    const go = (label, dir = 4) => { for (let i = 0; i < 100 && w3().label !== label; i++) { Z.sim_wheel_step(dir); t += 40; Z.sim_frame(t); r3(160); } return w3().label === label; };
    const hold = () => p3(BTN.PLAY, 700);
    const json = () => JSON.stringify(w3());
    const film = fs.readFileSync(path.join(__dirname, 'demo.orbf'));
    new Uint8Array(Z.memory.buffer, Z.sim_film_buf(), film.length).set(film);
    Z.sim_film_set(film.length);
    Z.sim_init(); r3(500);

    // the list
    p3(BTN.NEXT); r3(600);
    check('Playlists starts with New Playlist…', w3().view === 'Playlists' && w3().label === 'New Playlist…', json());
    const names = []; for (let i = 0; i < 4 + Z.sim_playlists(); i++) { Z.sim_wheel_step(4); r3(200); names.push(w3().label); }
    check('then the smart playlists, then every playlist, by name',
          names.join(',') === 'Recently Added,Most Played,Recently Played,Top Rated,Favourites,Late Night,Road Trip,Sunday Morning', names.join(','));
    go('Road Trip', -4);
    hold();
    let opts = []; for (let i = 0; i < 10; i++) { opts.push(w3().label); Z.sim_wheel_step(4); r3(200); }
    check('an iTunes playlist\'s options: shuffle it, queue it; no renaming or deleting it',
          opts[0] === 'Shuffle' && opts.includes('Play Next') && !opts.includes('Rename…') && !opts.includes('Delete Playlist…'), opts.join(','));
    p3(BTN.MENU); r3(500);
    p3(BTN.NEXT); r3(600);
    check('opening it lists its songs', w3().view === 'Road Trip' && w3().label === 'Afterglow Avenue', json());
    Z.sim_wheel_step(8); r3(300);
    const third = w3().label;
    p3(BTN.NEXT); r3(800);
    check('playing from its third song plays the playlist from there', w3().np === 1 && s3(Z.sim_title()) === third &&
          Z.sim_queue() === 10 && Z.sim_pos() === 2, `${s3(Z.sim_title())}, ${Z.sim_pos() + 1} of ${Z.sim_queue()}`);

    // Up Next
    hold();
    check('Up Next leads the options over Now Playing', w3().label === 'Up Next', json());
    p3(BTN.NEXT); r3(600);
    check('Up Next lists the songs still to come', w3().view === 'Up Next' && Z.sim_upnext() === 7, `${Z.sim_upnext()} to come, ${json()}`);
    const first = w3().label;
    Z.sim_wheel_step(4); r3(300);
    const second = w3().label;
    Z.sim_wheel_step(4); r3(300);
    const third2 = w3().label;
    Z.sim_wheel_step(-4); r3(300);
    hold();
    check('a song in Up Next can be taken out', w3().label === 'Remove from Up Next', json());
    p3(BTN.NEXT); r3(700);
    check('and is: the rest move up', w3().view === 'Up Next' && Z.sim_upnext() === 6 && w3().label === third2,
          `${second} removed: ${Z.sim_upnext()} to come, ${json()}`);
    p3(BTN.NEXT); r3(800);
    check('picking one in Up Next plays it', w3().np === 1 && s3(Z.sim_title()) === third2 && Z.sim_upnext() === 4,
          `${s3(Z.sim_title())}, ${Z.sim_upnext()} to come`);
    hold(); p3(BTN.NEXT); r3(600);
    hold(); go('Clear Up Next'); p3(BTN.NEXT); r3(700);
    check('Clear Up Next empties it, back in Now Playing', Z.sim_upnext() === 0 && w3().np === 1 && s3(Z.sim_title()) === third2,
          `${Z.sim_upnext()} to come, ${json()}`);
    void first;

    // a new playlist, from an album: named after it
    home(); go('Albums'); p3(BTN.NEXT); r3(600);
    Z.sim_wheel_step(4 * 5); r3(600);
    const alb = w3().label;
    hold(); go('Add to Playlist…'); p3(BTN.NEXT); r3(600);
    check('Add to Playlist… offers a new playlist, then your own', w3().view === 'Add to Playlist' && w3().label === 'New Playlist…', json());
    Z.sim_wheel_step(4); r3(300);
    check('(only your own: iTunes\' are left to iTunes)', w3().label === 'Favourites' && (() => { Z.sim_wheel_step(4); r3(300); return w3().label === 'Favourites'; })(), json());
    Z.sim_wheel_step(-8); r3(300);
    p3(BTN.NEXT); r3(600);
    check('a new one is named with the wheel', w3().view === 'New Playlist' && w3().row === 1 && w3().label === '', json());
    Z.sim_wheel_step(-4); r3(300); p3(BTN.NEXT); r3(800);                // Done, nothing typed: the album's name
    check('named after the album, with its songs', Z.sim_playlists() === 5 && w3().view === 'Albums', `${Z.sim_playlists()} playlists, ${json()}`);

    // one named by hand
    home(); go('Playlists'); p3(BTN.NEXT); r3(600);
    p3(BTN.NEXT); r3(600);                                                  // New Playlist…
    const type = ch => {
      const want = "\x01ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789&-'".indexOf(ch);
      for (let i = 0; i < 80 && w3().row !== want; i++) { Z.sim_wheel_step(w3().row < want ? 4 : -4); r3(150); }
      p3(BTN.NEXT); r3(200);
    };
    type('G'); type('Y'); type('M'); type(' '); type('M'); type('I'); type('X');
    check('typing: words start with capitals', w3().label === 'Gym Mix', json());
    p3(BTN.PREV); r3(200); p3(BTN.PREV); r3(200); p3(BTN.PREV); r3(200);
    check('⏮ takes letters back', w3().label === 'Gym ', json());
    type('2');
    Z.sim_wheel_step(-4 * 40); r3(500); p3(BTN.NEXT); r3(800);             // Done
    check('Done makes it, and opens it, empty', w3().view === 'Gym 2' && Z.sim_playlists() === 6, `${Z.sim_playlists()}, ${json()}`);

    // adding to it, and taking out
    home(); go('Songs'); p3(BTN.NEXT); r3(600);
    Z.sim_wheel_step(4 * 3); r3(300);
    const song = w3().label;
    hold(); go('Add to Playlist…'); p3(BTN.NEXT); r3(600);
    go('Gym 2'); p3(BTN.NEXT); r3(700);
    check('adding a song to it', w3().view === 'Songs' && w3().label === song, json());
    home(); go('Playlists'); p3(BTN.NEXT); r3(600); go('Gym 2'); p3(BTN.NEXT); r3(600);
    check('which then lists it', w3().view === 'Gym 2' && w3().label === song, json());
    hold(); go('Remove from Playlist'); p3(BTN.NEXT); r3(700);
    check('and Remove from Playlist takes it out again', w3().view === 'Gym 2' && w3().label === '', json());

    // renaming, a name that's taken, deleting
    p3(BTN.MENU); r3(500);
    hold(); go('Rename…'); p3(BTN.NEXT); r3(600);
    check('Rename… starts from the name', w3().view === 'Rename' && w3().label === 'Gym 2', json());
    p3(BTN.PREV); r3(200); type('3');
    Z.sim_wheel_step(-4 * 40); r3(500); p3(BTN.NEXT); r3(800);
    check('renamed, and still selected', w3().view === 'Playlists' && w3().label === 'Gym 3', json());
    p3(BTN.NEXT); r3(500);
    check('(opens as itself)', w3().view === 'Gym 3', json());
    p3(BTN.MENU); r3(500);
    hold(); go('Rename…'); p3(BTN.NEXT); r3(600);
    type('R');
    check('typing replaces the old name (it starts selected)', w3().view === 'Rename' && w3().label === 'R', json());
    for (const ch of 'OAD TRIP') type(ch);
    Z.sim_wheel_step(-4 * 40); r3(500); p3(BTN.NEXT); r3(800);
    check('a name that\'s taken isn\'t', w3().view === 'Rename' && w3().label === 'Road Trip', json());
    p3(BTN.MENU); r3(600);
    hold(); go('Delete Playlist…'); p3(BTN.NEXT); r3(600);
    check('Delete Playlist… asks first', w3().view === 'Delete' && w3().label === 'Cancel', json());
    Z.sim_wheel_step(4); r3(300); p3(BTN.NEXT); r3(800);
    check('and deletes it', w3().view === 'Playlists' && Z.sim_playlists() === 5, `${Z.sim_playlists()}, ${json()}`);

    // the EQ
    home(); go('Settings'); p3(BTN.NEXT); r3(600);
    go('EQ'); p3(BTN.NEXT); r3(600);
    check('EQ opens on its setting: off', w3().view === 'EQ' && w3().label === 'Off', json());
    go('Like AirPods'); p3(BTN.NEXT); r3(400);
    check('picking a preset sets it at once, staying in the list', Z.sim_eq() === 2 && w3().view === 'EQ', `${Z.sim_eq()}, ${json()}`);
    go('Rock'); p3(BTN.NEXT); r3(400);
    check('and another', Z.sim_eq() === 18, `${Z.sim_eq()}`);
    p3(BTN.MENU); r3(500); p3(BTN.NEXT); r3(600);
    check('it opens on the one that\'s set', w3().label === 'Rock', json());
    go('Off', -4); p3(BTN.NEXT); r3(400);
    check('Off turns it off', Z.sim_eq() === 0, `${Z.sim_eq()}`);
    p3(BTN.MENU); r3(500);

    // the clicker speaker
    go('Gramophone mode'); p3(BTN.NEXT); r3(300);
    check('Speaker: on without headphones', Z.sim_speaker() === 1, `${Z.sim_speaker()}`);
    p3(BTN.NEXT); r3(300);
    check('always', Z.sim_speaker() === 2, `${Z.sim_speaker()}`);
    p3(BTN.NEXT); r3(300);
    check('off', Z.sim_speaker() === 0, `${Z.sim_speaker()}`);

    // smart playlists and ratings
    // one row: a single detent, slow enough not to speed the list up
    const step1 = () => { Z.sim_wheel_step(4); t += 40; Z.sim_frame(t); r3(120); };
    const smart = name => { home(); go('Playlists'); p3(BTN.NEXT); r3(600); go(name); p3(BTN.NEXT); r3(600);
                            const out = []; for (let i = 0; i < 120; i++) { const l = w3().label; if (out.length && l === out[out.length - 1]) break; out.push(l); step1(); } return out; };
    const added = smart('Recently Added');
    check('Recently Added: the newest first', w3().view === 'Recently Added' && added.length > 20 && added[0] === 'Lunar Laundry', `${added.length}: ${added.slice(0, 3)}`);
    const most = smart('Most Played');
    check('Most Played: at most 25 songs', most.length > 5 && most.length <= 25, `${most.length}`);
    home(); go('Songs'); p3(BTN.NEXT); r3(600);
    go('Crosswind'); hold(); go('Rate Song…');
    check('a song\'s options can rate it', w3().label === 'Rate Song…', json());
    p3(BTN.NEXT); r3(500);
    check('the rating sheet opens on its rating', w3().view === 'Rate Song', json());
    go('4', -4); p3(BTN.NEXT); r3(500);
    hold(); go('Rate Song…'); p3(BTN.NEXT); r3(500);
    check('and keeps it', w3().label === '4', json());
    go('0', 4); p3(BTN.NEXT); r3(400); hold(); go('Rate Song…'); p3(BTN.NEXT); r3(500);
    check('No Rating takes it off', w3().label === '0', json());
    go('5', -4); p3(BTN.NEXT); r3(400);
    const top = smart('Top Rated');
    check('Top Rated lists a song rated 5', top.includes('Crosswind'), `${json()} ${top.length}: ${top.slice(0, 4)}`);
    // heard to the end: Recently Played, first
    home(); go('Songs'); p3(BTN.NEXT); r3(600); for (let i = 0; i < 200 && w3().label !== 'Updraft'; i++) { Z.sim_wheel_step(4); r3(260); } p3(BTN.NEXT); r3(600);
    Z.sim_seek(3600000); r3(800);
    const recent = smart('Recently Played');
    check('a song heard to the end leads Recently Played', recent[0] === 'Updraft', recent.slice(0, 3).join(','));

    // the lock screen
    const fbAt = (x, y) => new Uint16Array(Z.memory.buffer, Z.sim_fb(), 176 * 132)[y * 176 + x];
    const bright = (x0, y0, x1, y1) => { let n = 0; for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) { const p = fbAt(x, y); if ((p >> 11) > 26 && (p & 31) > 26) n++; } return n; };
    home(); r3(300);
    Z.sim_clock(10, 7); Z.sim_battery(64, 0);
    Z.sim_button(BTN.HOLD, 1); r3(500);
    const clockPx = bright(30, 26, 146, 62), restPx = bright(0, 0, 176, 20);
    check('hold on: the lock screen, its clock big', clockPx > 150 && restPx < 20, `${clockPx} clock, ${restPx} top`);
    const before = json(); p3(BTN.NEXT); r3(300);
    check('and buttons do nothing', json() === before, json());
    Z.sim_button(BTN.HOLD, 0); r3(500);
    check('hold off: back where it was', bright(30, 26, 146, 62) < clockPx / 2 && json() === before, json());

    // letter jump: a fast spin in Songs goes a letter a detent
    home(); go('Songs'); p3(BTN.NEXT); r3(600);
    const all = []; for (let i = 0; i < Z.sim_tracks() + 2; i++) { const l = w3().label; if (all.length && l === all[all.length - 1]) break; all.push(l); step1(); }
    Z.sim_wheel_step(-4000); r3(600);
    const ini = l => (/^[a-z]/i.test(l) ? l[0].toUpperCase() : '#');
    const rows = []; let pos = 0;
    for (let i = 0; i < 40; i++) { pos += 8; Z.sim_wheel_touch(pos % 96); r3(16); rows.push(w3().row); }
    Z.sim_wheel_touch(-1); r3(300);
    const starts = rows.filter((r, i) => i && r !== rows[i - 1]).every(r => r === 0 || ini(all[r]) !== ini(all[r - 1]));
    const letters = [...new Set(rows.map(r => ini(all[r])))];
    check('a fast spin through Songs: a letter a detent', starts && letters.length >= 4 && rows[rows.length - 1] > 20, `${letters.join('')}, rows ${rows.filter((r, i) => !i || r !== rows[i - 1]).join(',')}`);

    // genres and composers
    const rowsOf = () => { const out = []; for (let i = 0; i < 300; i++) { const l = w3().label; if (out.length && l === out[out.length - 1]) break; out.push(l); step1(); } return out; };
    home(); go('Genres'); p3(BTN.NEXT); r3(600);
    const gen = rowsOf();
    check('Genres: by name, the unknown last', w3().view === 'Genres' && gen.length >= 4 && gen[gen.length - 1] === 'Unknown Genre' &&
          gen.slice(0, -1).every((g, i, a) => !i || a[i - 1] < g), gen.join(','));
    go(gen[0], -4); p3(BTN.NEXT); r3(600);
    const gsongs = rowsOf();
    check('a genre lists its songs', w3().view === gen[0] && gsongs.length >= 8, `${json()} ${gsongs.length}`);
    hold(); opts = []; for (let i = 0; i < 8; i++) { opts.push(w3().label); Z.sim_wheel_step(4); r3(200); }
    check('a genre\'s options shuffle and queue it, never delete it', opts.includes('Play Next') && !opts.includes('Delete Playlist…'), opts.join(','));
    p3(BTN.MENU); r3(500);
    home(); go('Composers'); p3(BTN.NEXT); r3(600);
    const comp = rowsOf();
    check('Composers: by name', w3().view === 'Composers' && comp.includes('Mara Okafor') && comp[comp.length - 1] === 'Unknown Composer', comp.join(','));

    // search
    home(); go('Search'); p3(BTN.NEXT); r3(600);
    check('Search opens the typing wheel', w3().view === 'Search' && w3().row === 1, json());
    type('R'); type('A');
    const typed = w3().label;
    Z.sim_wheel_step(-4 * 40); r3(500); p3(BTN.NEXT); r3(800);
    const found = rowsOf();
    check('it finds the word starts: Neon Rain, not Parallel Park', found.includes('Neon Rain') && !found.includes('Parallel Park') &&
          found.every(l => /(^|[^a-z0-9])ra/i.test(l)), `${typed}: ${found.join(',')}`);
    go('Neon Rain', -4); p3(BTN.NEXT); r3(800);
    check('a song found plays, in its album', w3().np === 1 && s3(Z.sim_title()) === 'Neon Rain' && Z.sim_pos() === 2, `${s3(Z.sim_title())} ${Z.sim_pos()}`);

    // lyrics: timed ones follow the song
    hold(); go('Lyrics');
    check('a song with words has Lyrics in its options', w3().label === 'Lyrics', json());
    p3(BTN.NEXT); r3(600);
    check('Lyrics opens on the line being sung', w3().view === 'Lyrics' && w3().label === 'Neon rain on the', json());
    Z.sim_seek(15000); r3(600);
    check('and follows the song', w3().label === 'Keep the engine', json());
    p3(BTN.MENU); r3(600);
    check('MENU goes back to Now Playing', w3().np === 1, json());
    p3(BTN.MENU); r3(500);

    // audiobooks: a book's chapters, kept out of shuffling
    home(); go('Audiobooks'); p3(BTN.NEXT); r3(600);
    const books = rowsOf();
    check('Audiobooks: the books iTunes marks so', w3().view === 'Audiobooks' && books.join(',') === 'Winter Lighthouse', books.join(','));
    p3(BTN.NEXT); r3(600);
    const ch = rowsOf();
    check('a book opens to its chapters', w3().view === 'Winter Lighthouse' && ch.length === 6 && ch[0] === 'Chapter One', ch.join(','));
    p3(BTN.NEXT); r3(600);
    check('which play from there', w3().np === 1 && Z.sim_queue() === 6, `${Z.sim_queue()}`);
    p3(BTN.MENU); r3(500);
    home(); go('Shuffle All'); p3(BTN.NEXT); r3(800);
    check('Shuffle All leaves audiobooks out', Z.sim_queue() === Z.sim_tracks() - 6, `${Z.sim_queue()} of ${Z.sim_tracks()}`);
    p3(BTN.MENU); r3(500);

    // films
    {
      const fw = () => { const [view, sec, name, st] = s3(Z.sim_where()).split('|'); return { view, sec: +sec, name, st }; };
      const fbZ = () => new Uint16Array(Z.memory.buffer, Z.sim_fb(), 176 * 132);
      const lit = (y0, y1) => { const f = fbZ(); let n = 0; for (let i = y0 * 176; i < y1 * 176; i++) if (f[i]) n++; return n; };
      const white = (y0, y1) => { const f = fbZ(); let n = 0; for (let i = y0 * 176; i < y1 * 176; i++) if (f[i] === 0xffff) n++; return n; };
      home(); go('Movies'); p3(BTN.NEXT); r3(600);
      check('Movies lists the films', w3().view === 'Movies' && w3().label === 'Mandelbrot Dive', json());
      p3(BTN.NEXT); r3(2600);
      let f = fw();
      check('a film plays, full screen', f.view === 'Film' && f.sec >= 2 && f.st === '2' && lit(20, 112) > 176 * 80, `${JSON.stringify(f)} ${lit(20, 112)}`);
      r3(1600);                                   // 4.5 s: no words now, and the name and the bar gone
      const quiet = white(100, 132);
      let drawn = 0, steps = 0;                   // 12 frames a second, the screen drawn for each and no more
      for (let k = 0; k < 600; k += 16) { t += 16; Z.sim_frame(t); steps++; drawn += Z.sim_drew(); }
      check('between its frames the screen is left alone', drawn >= 5 && drawn <= 12, `${drawn} of ${steps}`);
      r3(1100);                                   // 6.2 s: two lines of words
      const words = white(100, 132);
      check('with its subtitles, when they come', quiet < 20 && words > 60, `${quiet} then ${words}`);
      p3(BTN.PLAY); const at = fw().sec; r3(2000);
      check('⏯ pauses the film', fw().st === '3' && fw().sec === at, JSON.stringify(fw()));
      p3(BTN.PLAY); p3(BTN.PREV); r3(100);
      check('⏮ goes back 10 s', fw().sec <= 1, JSON.stringify(fw()));
      Z.sim_button(BTN.NEXT, 1); r3(1100); Z.sim_button(BTN.NEXT, 0); r3(300);
      f = fw();
      check('holding ⏭ fast-forwards', f.sec >= 4 && f.sec <= 9, JSON.stringify(f));
      p3(BTN.MENU); r3(600);
      const saved = Z.sim_film_saved();
      check('MENU stops it, keeping the place', w3().view === 'Movies' && Math.abs(saved / 1000 - f.sec) <= 2, `${json()} saved=${saved}`);
      p3(BTN.NEXT); r3(400);
      check('and it carries on from there', fw().view === 'Film' && fw().sec >= Math.floor(saved / 1000), JSON.stringify(fw()));
      r3(9000);
      check('at the end, back to the list, from the start next time', w3().view === 'Movies' && Z.sim_film_saved() === 0, `${json()} ${Z.sim_film_saved()}`);
    }

    // shuffle albums
    home(); go('Shuffle Albums'); p3(BTN.NEXT); r3(800);
    check('Shuffle Albums plays every album, whole (not audiobooks)', w3().np === 1 && Z.sim_queue() === Z.sim_tracks() - 6 && Z.sim_pos() === 0, `${Z.sim_queue()} of ${Z.sim_tracks()}`);
    p3(BTN.MENU); r3(500);

    // the sound, and Appearance
    home(); go('Settings'); p3(BTN.NEXT); r3(600);
    go('Crossfade'); p3(BTN.NEXT); r3(300);
    check('Crossfade turns on', Z.sim_crossfade() === 1, `${Z.sim_crossfade()}`);
    go('Sound Check'); p3(BTN.NEXT); r3(300);
    check('Sound Check turns on', Z.sim_soundcheck() === 1, `${Z.sim_soundcheck()}`);
    go('Appearance'); p3(BTN.NEXT); r3(500);
    const lum = () => { const p = fbAt(3, 120); return (p >> 11) + (p >> 5 & 63) / 2 + (p & 31); };
    check('Appearance: Light, kept', (Z.sim_prefs() & 64) && lum() > 80, `${Z.sim_prefs()} ${lum()}`);
    p3(BTN.NEXT); r3(500);
    check('and back to Dark', !(Z.sim_prefs() & 64) && lum() < 20, `${Z.sim_prefs()} ${lum()}`);
  }

  console.log(failed ? `${failed} failed` : 'all passed');
  process.exit(failed ? 1 : 0);
})();
