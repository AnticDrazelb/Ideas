/* ORBIT's film converter: what film.html does in the browser (and
 * tools/mkfilm.js in Node, for the tests). It turns frames into ORBIT's film
 * file (the format is in ../src/movie.h) and copies a film's AAC sound out
 * into an .m4a, untouched, for the iPod to play beside it. */
(function (root) {
'use strict';

const MAX_W = 176, MAX_H = 132;

/* the picture's size on the iPod: the whole width, or the whole height for
 * anything taller than 4:3; multiples of 4 */
function frameSize(vw, vh) {
    let w = MAX_W, h = Math.round(MAX_W * vh / vw / 4) * 4;
    if (h > MAX_H) { h = MAX_H; w = Math.round(MAX_H * vw / vh / 4) * 4; }
    return { w: Math.max(4, w), h: Math.max(4, h) };
}

/* ------------------------------------------------------------ the picture */

const q5 = v => Math.min(31, Math.max(0, Math.round(v * 31 / 255)));
const q6 = v => Math.min(63, Math.max(0, Math.round(v * 63 / 255)));
const pack = (r, g, b) => q5(r) << 11 | q6(g) << 5 | q5(b);
const R8 = c => { const v = c >> 11; return v << 3 | v >> 2; };
const G8 = c => { const v = c >> 5 & 63; return v << 2 | v >> 4; };
const B8 = c => { const v = c & 31; return v << 3 | v >> 2; };
const WR = 3, WG = 4, WB = 2;              /* green counts most, as eyes see it */
const BITS = [2, 18, 50, 98];              /* each kind of block, with its 2 bits in the map */

class Encoder {
    /* bytesPerSec: what the picture may take, on average */
    constructor(w, h, fps, bytesPerSec, key) {
        this.w = w; this.h = h; this.key = key || Math.min(fps * 2, 32);   /* a keyframe every 2 s, or 32 frames */
        this.bw = w >> 2; this.nb = this.bw * (h >> 2);
        this.prev = new Uint16Array(w * h);    /* the picture as the iPod has it */
        this.target = bytesPerSec / fps;
        this.avg = this.target;
        this.lambda = 40;
        this.n = 0;
        this.out = new Uint8Array(4 + ((this.nb + 3) >> 2) + this.nb * 12);
        this.pr = new Int32Array(16); this.pg = new Int32Array(16); this.pb = new Int32Array(16);
        this.cr = new Float64Array(4); this.cg = new Float64Array(4); this.cb = new Float64Array(4);
        this.idx = new Uint8Array(16); this.best = new Uint8Array(16);
    }

    /* the error of showing colour c565 for pixel i */
    err1(i, c) {
        const dr = this.pr[i] - R8(c), dg = this.pg[i] - G8(c), db = this.pb[i] - B8(c);
        return WR * dr * dr + WG * dg * dg + WB * db * db;
    }

    /* k colours for the block: k-means from colours spread by brightness;
     * returns the error, with the colours in cols and each pixel's in idx */
    cluster(k, cols) {
        const pr = this.pr, pg = this.pg, pb = this.pb, cr = this.cr, cg = this.cg, cb = this.cb, idx = this.idx;
        const lum = [];
        for (let i = 0; i < 16; i++) lum.push([pr[i] * 3 + pg[i] * 6 + pb[i], i]);
        lum.sort((a, b) => a[0] - b[0]);
        for (let j = 0; j < k; j++) {
            let r = 0, g = 0, b = 0, n = 0;
            for (let q = (j * 16 / k) | 0; q < ((j + 1) * 16 / k) | 0; q++) { const i = lum[q][1]; r += pr[i]; g += pg[i]; b += pb[i]; n++; }
            cr[j] = r / n; cg[j] = g / n; cb[j] = b / n;
        }
        for (let it = 0; it < 3; it++) {
            const sr = [0, 0, 0, 0], sg = [0, 0, 0, 0], sb = [0, 0, 0, 0], sn = [0, 0, 0, 0];
            for (let i = 0; i < 16; i++) {
                let bj = 0, be = Infinity;
                for (let j = 0; j < k; j++) {
                    const dr = pr[i] - cr[j], dg = pg[i] - cg[j], db = pb[i] - cb[j];
                    const e = WR * dr * dr + WG * dg * dg + WB * db * db;
                    if (e < be) { be = e; bj = j; }
                }
                idx[i] = bj; sr[bj] += pr[i]; sg[bj] += pg[i]; sb[bj] += pb[i]; sn[bj]++;
            }
            for (let j = 0; j < k; j++) if (sn[j]) { cr[j] = sr[j] / sn[j]; cg[j] = sg[j] / sn[j]; cb[j] = sb[j] / sn[j]; }
        }
        for (let j = 0; j < k; j++) cols[j] = pack(cr[j], cg[j], cb[j]);
        let total = 0;
        for (let i = 0; i < 16; i++) {
            let bj = 0, be = Infinity;
            for (let j = 0; j < k; j++) { const e = this.err1(i, cols[j]); if (e < be) { be = e; bj = j; } }
            idx[i] = bj; total += be;
        }
        return total;
    }

    /* one frame, RGBA (w x h): the frame's data (empty: the same as the last) */
    frame(rgba) {
        const { w, nb, bw, prev, pr, pg, pb, idx } = this;
        const key = this.n % this.key === 0, lam = this.lambda;
        const out = this.out, mapb = (nb + 3) >> 2;
        out.fill(0, 0, mapb);
        let d = mapb, any = false;
        const c2 = [0, 0], c4 = [0, 0, 0, 0];
        for (let b = 0; b < nb; b++) {
            const x0 = (b % bw) * 4, y0 = ((b / bw) | 0) * 4;
            let sr = 0, sg = 0, sb = 0, eskip = 0;
            for (let i = 0; i < 16; i++) {
                const p = (y0 + (i >> 2)) * w + x0 + (i & 3), o = p * 4;
                pr[i] = rgba[o]; pg[i] = rgba[o + 1]; pb[i] = rgba[o + 2];
                sr += pr[i]; sg += pg[i]; sb += pb[i];
                if (!key) eskip += this.err1(i, prev[p]);
            }
            /* the cheapest for how it looks, each bit costing lam */
            let kind = 0, cost = key ? Infinity : eskip;
            const flat = pack(sr / 16, sg / 16, sb / 16);
            let eflat = 0;
            for (let i = 0; i < 16; i++) eflat += this.err1(i, flat);
            if (eflat + lam * BITS[1] < cost) { kind = 1; cost = eflat + lam * BITS[1]; }
            let m2 = 0, m4 = 0;
            if (eflat > lam * (BITS[2] - BITS[1])) {
                const e2 = this.cluster(2, c2);
                if (e2 + lam * BITS[2] < cost) {
                    kind = 2; cost = e2 + lam * BITS[2];
                    for (let i = 0; i < 16; i++) m2 |= idx[i] << i;
                }
                if (e2 > lam * (BITS[3] - BITS[2])) {
                    const e4 = this.cluster(4, c4);
                    if (e4 + lam * BITS[3] < cost) {
                        kind = 3; cost = e4 + lam * BITS[3];
                        for (let i = 0; i < 16; i++) m4 += idx[i] * 2 ** (2 * i);
                    }
                }
            }
            if (!kind) continue;
            any = true;
            out[b >> 2] |= kind << ((b & 3) * 2);
            const put16 = v => { out[d++] = v & 255; out[d++] = v >> 8 & 255; };
            const px = new Array(16);
            if (kind === 1) { put16(flat); px.fill(flat); }
            else if (kind === 2) {
                put16(c2[0]); put16(c2[1]); put16(m2);
                for (let i = 0; i < 16; i++) px[i] = c2[m2 >> i & 1];
            } else {
                for (let j = 0; j < 4; j++) put16(c4[j]);
                const lo = m4 % 65536, hi = Math.floor(m4 / 65536);
                put16(lo); put16(hi);
                for (let i = 0; i < 16; i++) px[i] = c4[Math.floor(m4 / 2 ** (2 * i)) & 3];
            }
            for (let i = 0; i < 16; i++) prev[(y0 + (i >> 2)) * w + x0 + (i & 3)] = px[i];
        }
        this.n++;
        const bytes = any || key ? d : 0;
        /* steer toward the size asked for */
        this.avg = this.avg * 0.92 + (bytes + 4) * 0.08;
        this.lambda = Math.min(20000, Math.max(0.5, lam * Math.min(1.25, Math.max(0.8, Math.pow(this.avg / this.target, 0.6)))));
        return out.slice(0, bytes);
    }
}

const u16 = (a, o, v) => { a[o] = v & 255; a[o + 1] = v >> 8 & 255; };
const u32 = (a, o, v) => { a[o] = v & 255; a[o + 1] = v >>> 8 & 255; a[o + 2] = v >>> 16 & 255; a[o + 3] = v >>> 24 & 255; };

/* the film file, a piece at a time: parts() is it, in order */
class Writer {
    constructor(w, h, fps, key) {
        this.w = w; this.h = h; this.fps = fps; this.key = key;
        this.chunks = []; this.offsets = []; this.pos = 64;
    }
    add(data) {
        this.offsets.push(this.pos);
        const s = new Uint8Array(4); u32(s, 0, data.length);
        this.chunks.push(s, data); this.pos += 4 + data.length;
    }
    /* subs: [{ from, to, text }] (ms); delay: ms the sound starts into the film */
    finish(lenMs, subs, delay) {
        const n = this.offsets.length, index = new Uint8Array(n * 4);
        this.offsets.forEach((o, i) => u32(index, i * 4, o));
        const subsAt = this.pos + index.length;
        subs = (subs || []).filter(s => s.to > s.from).sort((a, b) => a.from - b.from);
        const enc = new TextEncoder(), texts = subs.map(s => {
            let t = enc.encode(s.text);
            if (t.length > 255) { t = t.slice(0, 255); while (t.length && (t[t.length - 1] & 0xc0) === 0x80) t = t.slice(0, -1); if (t.length && t[t.length - 1] >= 0xc0) t = t.slice(0, -1); }
            const z = new Uint8Array(t.length + 1); z.set(t); return z;
        });
        const table = new Uint8Array(subs.length * 12);
        let at = subsAt + table.length;
        subs.forEach((s, i) => { u32(table, i * 12, s.from); u32(table, i * 12 + 4, s.to); u32(table, i * 12 + 8, at); at += texts[i].length; });
        const h = new Uint8Array(64);
        h.set([79, 82, 66, 70]); u16(h, 4, 1); u16(h, 6, 64);
        u16(h, 8, this.w); u16(h, 10, this.h); u16(h, 12, this.fps); u16(h, 14, 1);
        u32(h, 16, n); u16(h, 20, this.key); u16(h, 22, 0);
        u32(h, 24, this.pos); u32(h, 28, subsAt); u32(h, 32, subs.length); u32(h, 36, Math.round(lenMs));
        u32(h, 40, (delay | 0) >>> 0);
        return [h, ...this.chunks, index, table, ...texts];
    }
}

/* ------------------------------------------------------------ subtitles */

/* .srt or .vtt: [{ from, to, text }] */
function parseSubs(text) {
    const out = [], t = text.replace(/\r/g, '').replace(/^\uFEFF/, '');
    const re = /(?:(\d+):)?(\d{1,2}):(\d{2})[,.](\d{3})\s*-->\s*(?:(\d+):)?(\d{1,2}):(\d{2})[,.](\d{3})[^\n]*\n([\s\S]*?)(?:\n\s*\n|$)/g;
    const ms = (h, m, s, f) => ((+(h || 0) * 60 + +m) * 60 + +s) * 1000 + +f;
    let m;
    while ((m = re.exec(t))) {
        const words = m[9].split('\n').map(l => l.replace(/<[^>]*>/g, '').replace(/\{\\[^}]*\}/g, '').trim())
            .filter(l => l && !/^\d+$/.test(l)).join('\n');
        if (words) out.push({ from: ms(m[1], m[2], m[3], m[4]), to: ms(m[5], m[6], m[7], m[8]), text: words });
    }
    return out;
}

/* ------------------------------------------------------------ the sound */

const be32 = (a, o) => (a[o] << 24 | a[o + 1] << 16 | a[o + 2] << 8 | a[o + 3]) >>> 0;
const be16 = (a, o) => a[o] << 8 | a[o + 1];
const be64 = (a, o) => be32(a, o) * 4294967296 + be32(a, o + 4);
const fourcc = (a, o) => String.fromCharCode(a[o], a[o + 1], a[o + 2], a[o + 3]);

function children(a, start, end) {
    const out = [];
    for (let p = start; p + 8 <= end;) {
        let size = be32(a, p), hdr = 8;
        const type = fourcc(a, p + 4);
        if (size === 1) { size = be64(a, p + 8); hdr = 16; } else if (size === 0) size = end - p;
        if (size < hdr || p + size > end) break;
        out.push({ type, at: p, data: p + hdr, end: p + size });
        p += size;
    }
    return out;
}
const child = (a, box, type) => children(a, box.data, box.end).find(b => b.type === type);

/* read(off, len) -> Promise<Uint8Array>; size: the file's.
 * Returns { parts, ms, delay } for an .m4a of the film's AAC sound. */
async function soundtrack(read, size) {
    let moov = null;
    for (let p = 0; p + 8 <= size;) {
        const h = await read(p, 16);
        let s = be32(h, 0), hdr = 8;
        if (s === 1) { s = be64(h, 8); hdr = 16; } else if (s === 0) s = size - p;
        if (s < hdr) break;
        if (fourcc(h, 4) === 'moov') { moov = await read(p, s); break; }
        p += s;
    }
    if (!moov) throw new Error("This isn't a film ORBIT can read (no MP4 index)");
    const a = moov, top = { data: 8, end: a.length };
    let mvTs = 1000;
    const mvhd = child(a, top, 'mvhd');
    if (mvhd) mvTs = be32(a, mvhd.data + (a[mvhd.data] === 1 ? 20 : 12));
    let found = null, other = false;
    for (const trak of children(a, 8, a.length).filter(b => b.type === 'trak')) {
        const mdia = child(a, trak, 'mdia'); if (!mdia) continue;
        const hdlr = child(a, mdia, 'hdlr');
        if (!hdlr || fourcc(a, hdlr.data + 8) !== 'soun') continue;
        const stbl = child(a, child(a, mdia, 'minf') || { data: 0, end: 0 }, 'stbl');
        const stsd = stbl && child(a, stbl, 'stsd');
        if (!stsd) continue;
        if (fourcc(a, stsd.data + 12) !== 'mp4a') { other = true; continue; }
        found = { trak, mdia, stbl, stsd };
        break;
    }
    if (!found) throw new Error(other ? "The film's sound isn't AAC, which this page can copy" : 'The film has no sound');
    const { trak, mdia, stbl, stsd } = found;
    const mdhd = child(a, mdia, 'mdhd'), v1 = a[mdhd.data] === 1;
    const ts = be32(a, mdhd.data + (v1 ? 20 : 12));
    const dur = v1 ? be64(a, mdhd.data + 24) : be32(a, mdhd.data + 16);
    const lang = be16(a, mdhd.data + (v1 ? 32 : 20));
    /* the sound's place in the film: any empty stretch at its start */
    let delay = 0;
    const edts = child(a, trak, 'edts'), elst = edts && child(a, edts, 'elst');
    if (elst) {
        const ev1 = a[elst.data] === 1, n = be32(a, elst.data + 4), es = ev1 ? 20 : 12;
        for (let i = 0; i < n; i++) {
            const o = elst.data + 8 + i * es;
            const segDur = ev1 ? be64(a, o) : be32(a, o), mt = ev1 ? be64(a, o + 8) : (be32(a, o + 4) | 0);
            if (mt === -1 || mt === 18446744073709552000) delay += segDur * 1000 / mvTs; else break;
        }
    }
    /* each sample's size and where it is */
    const stsz = child(a, stbl, 'stsz'), stsc = child(a, stbl, 'stsc');
    const stco = child(a, stbl, 'stco') || child(a, stbl, 'co64'), wide = stco && stco.type === 'co64';
    if (!stsz || !stsc || !stco) throw new Error("The film's sound can't be found in it");
    const fixed = be32(a, stsz.data + 4), n = be32(a, stsz.data + 8);
    const sizes = new Uint32Array(n);
    for (let i = 0; i < n; i++) sizes[i] = fixed || be32(a, stsz.data + 12 + i * 4);
    const nch = be32(a, stco.data + 4), chunkAt = i => wide ? be64(a, stco.data + 8 + i * 8) : be32(a, stco.data + 8 + i * 4);
    const nsc = be32(a, stsc.data + 4), sc = [];
    for (let i = 0; i < nsc; i++) sc.push([be32(a, stsc.data + 8 + i * 12), be32(a, stsc.data + 12 + i * 12)]);
    const runs = [];                       /* [offset, bytes] of samples together in the file */
    let k = 0;
    for (let c = 0, j = 0; c < nch && k < n; c++) {
        while (j + 1 < sc.length && c + 1 >= sc[j + 1][0]) j++;
        let off = chunkAt(c), bytes = 0;
        for (let s = 0; s < sc[j][1] && k < n; s++) bytes += sizes[k++];
        runs.push([off, bytes]);
    }
    if (k < n) throw new Error("The film's sound is cut short");
    /* the .m4a: its own index, a second of sound to a chunk */
    const per = Math.max(1, Math.round(ts / 1024)), chunks = Math.ceil(n / per);
    const box = (type, ...parts) => {
        const len = 8 + parts.reduce((s, p) => s + p.length, 0), o = new Uint8Array(len);
        u32be(o, 0, len); for (let i = 0; i < 4; i++) o[4 + i] = type.charCodeAt(i);
        let p = 8; for (const q of parts) { o.set(q, p); p += q.length; }
        return o;
    };
    const words = (...v) => { const o = new Uint8Array(v.length * 4); v.forEach((x, i) => u32be(o, i * 4, x)); return o; };
    const str = s => new Uint8Array([...s].map(c => c.charCodeAt(0)));
    const matrix = words(0x10000, 0, 0, 0, 0x10000, 0, 0, 0, 0x40000000);
    const d32 = Math.min(dur, 0xffffffff);
    const mvhdN = box('mvhd', words(0, 0, 0, ts, d32, 0x10000), new Uint8Array([1, 0, 0, 0]), words(0, 0), matrix, words(0, 0, 0, 0, 0, 0, 2));
    const tkhd = box('tkhd', words(7, 0, 0, 1, 0, d32, 0, 0, 0), new Uint8Array([1, 0, 0, 0]), matrix, words(0, 0));
    const mdhdN = box('mdhd', words(0, 0, 0, ts, d32), new Uint8Array([lang >> 8, lang & 255, 0, 0]));
    const hdlrN = box('hdlr', words(0, 0), str('soun'), words(0, 0, 0), str('SoundHandler\0'));
    const smhd = box('smhd', words(0, 0));
    const dinf = box('dinf', box('dref', words(0, 1), box('url ', words(1))));
    const stscN = n % per ? box('stsc', words(0, 2, 1, per, 1, chunks, n % per, 1)) : box('stsc', words(0, 1, 1, per, 1));
    const stszB = new Uint8Array(12 + n * 4); u32be(stszB, 8, n); for (let i = 0; i < n; i++) u32be(stszB, 12 + i * 4, sizes[i]);
    const stszN = box('stsz', stszB);
    const copy = b => a.slice(b.at, b.end);
    const stts = child(a, stbl, 'stts');
    const build = base => {
        const co = new Uint8Array(8 + chunks * 4); u32be(co, 4, chunks);
        let p = base;
        for (let c = 0, i = 0; c < chunks; c++) { u32be(co, 8 + c * 4, p); for (let s = 0; s < per && i < n; s++) p += sizes[i++]; }
        const stblN = box('stbl', copy(stsd), copy(stts), stscN, stszN, box('stco', co));
        return box('moov', mvhdN, box('trak', tkhd, box('mdia', mdhdN, hdlrN, box('minf', smhd, dinf, stblN))));
    };
    const ftyp = box('ftyp', str('M4A '), words(0x200), str('M4A mp42isom'));
    const total = runs.reduce((s, r) => s + r[1], 0);
    let moovN = build(0);
    const base = ftyp.length + moovN.length + 8;
    moovN = build(base);
    const mdatH = new Uint8Array(8); u32be(mdatH, 0, 8 + total); mdatH.set(str('mdat'), 4);
    return {
        head: [ftyp, moovN, mdatH], runs, bytes: base + total,
        ms: dur * 1000 / ts, delay: Math.round(delay),
        /* the sound itself, a run at a time */
        async *body() { for (const [off, len] of runs) yield await read(off, len); },
    };
}
function u32be(a, o, v) { a[o] = v >>> 24 & 255; a[o + 1] = v >>> 16 & 255; a[o + 2] = v >>> 8 & 255; a[o + 3] = v & 255; }

const api = { frameSize, Encoder, Writer, parseSubs, soundtrack, MAX_W, MAX_H };
if (typeof module !== 'undefined' && module.exports) module.exports = api;
else root.ORBITFilm = api;
})(this);
