#!/usr/bin/env node
/* A film for ORBIT from the command line, with ffmpeg reading the film:
 * what film.html does in the browser (and how the tests make theirs).
 *   node tools/mkfilm.js film.mp4 out.orbf [--fps 12] [--rate 32000]
 *        [--subs film.srt] [--sound out.m4a] [--dump picture.raw] [--secs N] */
'use strict';
const fs = require('fs'), { spawnSync, spawn } = require('child_process');
const F = require('./film.js');
const args = process.argv.slice(2), opt = {};
for (let i = 0; i < args.length; i++) if (args[i].startsWith('--')) opt[args[i].slice(2)] = args[++i]; else (opt._ = opt._ || []).push(args[i]);
const [input, output] = opt._ || [];
if (!input || !output) { console.error('usage: mkfilm.js film.mp4 out.orbf [--fps 12] [--rate 32000] [--subs f.srt] [--sound out.m4a]'); process.exit(2); }
const fps = +(opt.fps || 12), rate = +(opt.rate || 32000);
const probe = JSON.parse(spawnSync('ffprobe', ['-v', 'error', '-select_streams', 'v:0', '-show_entries', 'stream=width,height:format=duration', '-of', 'json', input]).stdout);
const vw = probe.streams[0].width, vh = probe.streams[0].height;
let dur = +probe.format.duration * 1000;
if (opt.secs) dur = Math.min(dur, +opt.secs * 1000);
const { w, h } = F.frameSize(vw, vh);
const enc = new F.Encoder(w, h, fps, rate), out = new F.Writer(w, h, fps, enc.key);
const dump = opt.dump ? fs.openSync(opt.dump, 'w') : null;
const ff = spawn('ffmpeg', ['-v', 'error', '-i', input, ...(opt.secs ? ['-t', opt.secs] : []),
    '-vf', `fps=${fps},scale=${w}:${h}:flags=area`, '-f', 'rawvideo', '-pix_fmt', 'rgba', '-']);
const fsz = w * h * 4;
let pend = Buffer.alloc(0), frames = 0;
ff.stdout.on('data', d => {
    pend = Buffer.concat([pend, d]);
    while (pend.length >= fsz) {
        out.add(enc.frame(pend.subarray(0, fsz)));
        if (dump) fs.writeSync(dump, Buffer.from(enc.prev.buffer));
        pend = pend.subarray(fsz); frames++;
    }
});
ff.on('close', async () => {
    let delay = 0;
    if (opt.sound) {
        const fd = fs.openSync(input, 'r'), size = fs.fstatSync(fd).size;
        const read = async (off, len) => { const b = Buffer.alloc(Math.min(len, size - off)); fs.readSync(fd, b, 0, b.length, off); return new Uint8Array(b); };
        const s = await F.soundtrack(read, size);
        const o = fs.openSync(opt.sound, 'w');
        for (const p of s.head) fs.writeSync(o, p);
        for await (const p of s.body()) fs.writeSync(o, p);
        fs.closeSync(o);
        delay = s.delay;
    }
    const subs = opt.subs ? F.parseSubs(fs.readFileSync(opt.subs, 'utf8')) : [];
    const o = fs.openSync(output, 'w');
    let bytes = 0;
    for (const p of out.finish(frames * 1000 / fps, subs, delay)) { fs.writeSync(o, p); bytes += p.length; }
    fs.closeSync(o);
    if (dump) fs.closeSync(dump);
    console.log(`${output}: ${w}x${h} ${frames} frames at ${fps} fps, ${bytes} bytes (${Math.round(bytes * 8 / (frames / fps) / 1000)} kbps), ${subs.length} subtitles`);
});
