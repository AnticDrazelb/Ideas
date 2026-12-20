/* ORBIT's films: see movie.h for the file. */
#include "movie.h"

static struct {
    int w, h, bw, nb, mapb;
    uint32_t frames, rate, scale, key, index, subs, nsubs, len;
    int32_t delay;
} H;
static uint16_t *px;
static uint8_t *buf;
static int cap;
static int32_t cur = -1;                  /* the frame px has */
static uint32_t next_at;                  /* where the frame after it starts */

static uint32_t le16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }
static uint32_t le32(const uint8_t *p) { return le16(p) | le16(p + 2) << 16; }

static int read_at(uint32_t off, void *to, int n) { return plat_movie_read(off, to, n) == n ? 0 : -1; }

static int sub_i = -2;                    /* the subtitle in sub_txt, -1 none */
static uint32_t gap_lo, gap_hi;           /* the time it's shown, or the time none is */
static char sub_txt[256];

int mv_open(void *mem, int size)
{
    uint8_t h[64];
    cur = -1; sub_i = -2; gap_lo = gap_hi = 0;
    if (read_at(0, h, 64) || h[0] != 'O' || h[1] != 'R' || h[2] != 'B' || h[3] != 'F' || le16(h + 4) != 1) return -1;
    H.w = (int)le16(h + 8); H.h = (int)le16(h + 10);
    H.rate = le16(h + 12); H.scale = le16(h + 14);
    H.frames = le32(h + 16); H.key = le16(h + 20);
    H.index = le32(h + 24); H.subs = le32(h + 28); H.nsubs = le32(h + 32); H.len = le32(h + 36);
    H.delay = (int32_t)le32(h + 40);
    if (!H.w || !H.h || H.w > MV_MAX_W || H.h > MV_MAX_H || (H.w | H.h) & 3 || !H.rate || !H.scale
        || H.rate > 30 || !H.frames || !H.key) return -1;
    H.bw = H.w / 4; H.nb = H.bw * (H.h / 4); H.mapb = (H.nb + 3) / 4;
    int pic = H.w * H.h * 2;
    px = (uint16_t *)mem;
    buf = (uint8_t *)mem + pic;
    cap = size - pic;
    if (cap < H.mapb + H.nb * 12) return -1;
    for (int i = 0; i < H.w * H.h; i++) px[i] = 0;
    return 0;
}

int mv_w(void) { return H.w; }
int mv_h(void) { return H.h; }
uint32_t mv_len(void) { return H.len; }
int32_t mv_delay(void) { return H.delay; }
const uint16_t *mv_pixels(void) { return px; }

uint32_t mv_frame_at(uint32_t ms)
{
    uint32_t f = ms * H.rate / (H.scale * 1000u);         /* (rate <= 30: good for 39 hours) */
    return f < H.frames ? f : H.frames - 1;
}

/* the next frame, onto the last */
static int decode_next(void)
{
    uint8_t s[4];
    if (read_at(next_at, s, 4)) return -1;
    uint32_t n = le32(s);
    next_at += 4 + n;
    cur++;
    if (!n) return 0;
    if (n > (uint32_t)cap || read_at(next_at - n, buf, (int)n)) return -1;
    const uint8_t *map = buf, *d = buf + H.mapb, *end = buf + n;
    int w = H.w;
    for (int b = 0; b < H.nb; b++) {
        int kind = map[b >> 2] >> ((b & 3) * 2) & 3;
        if (!kind) continue;
        uint16_t *o = px + (b / H.bw) * 4 * w + (b % H.bw) * 4;
        if (kind == 1) {
            if (d + 2 > end) return -1;
            uint16_t c = (uint16_t)le16(d); d += 2;
            for (int y = 0; y < 4; y++, o += w) o[0] = o[1] = o[2] = o[3] = c;
        } else if (kind == 2) {
            if (d + 6 > end) return -1;
            uint16_t c[2] = { (uint16_t)le16(d), (uint16_t)le16(d + 2) };
            uint32_t m = le16(d + 4); d += 6;
            for (int y = 0; y < 4; y++, o += w, m >>= 4) {
                o[0] = c[m & 1]; o[1] = c[m >> 1 & 1]; o[2] = c[m >> 2 & 1]; o[3] = c[m >> 3 & 1];
            }
        } else {
            if (d + 12 > end) return -1;
            uint16_t c[4] = { (uint16_t)le16(d), (uint16_t)le16(d + 2), (uint16_t)le16(d + 4), (uint16_t)le16(d + 6) };
            uint32_t m = le32(d + 8); d += 12;
            for (int y = 0; y < 4; y++, o += w, m >>= 8) {
                o[0] = c[m & 3]; o[1] = c[m >> 2 & 3]; o[2] = c[m >> 4 & 3]; o[3] = c[m >> 6 & 3];
            }
        }
    }
    return 1;
}

int mv_show(uint32_t frame)
{
    if (frame >= H.frames) frame = H.frames - 1;
    if ((int32_t)frame == cur) return 0;
    /* onward from here if it's near, else from the keyframe before it */
    if (cur < 0 || (int32_t)frame < cur || frame - (uint32_t)cur > H.key) {
        uint32_t k = frame - frame % H.key;
        uint8_t s[4];
        if (read_at(H.index + 4 * k, s, 4)) return 0;
        next_at = le32(s);
        cur = (int32_t)k - 1;
    }
    int changed = 0;
    while (cur < (int32_t)frame) {
        int r = decode_next();
        if (r < 0) { cur = -1; return changed; }
        changed |= r;
    }
    return changed;
}

const char *mv_sub(uint32_t ms)
{
    if (!H.nsubs) return 0;
    if (sub_i != -2 && ms >= gap_lo && ms < gap_hi) return sub_i >= 0 ? sub_txt : 0;
    /* the last that starts by then */
    uint8_t e[12];
    int lo = 0, hi = (int)H.nsubs - 1, at = -1;
    uint32_t at_end = 0;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (read_at(H.subs + 12 * (uint32_t)mid, e, 12)) return 0;
        if (le32(e) <= ms) { at = mid; at_end = le32(e + 4); lo = mid + 1; }
        else hi = mid - 1;
    }
    uint32_t next = 0xffffffffu;
    if (at + 1 < (int)H.nsubs && !read_at(H.subs + 12 * (uint32_t)(at + 1), e, 12)) next = le32(e);
    if (at >= 0 && ms < at_end) {
        if (read_at(H.subs + 12 * (uint32_t)at, e, 12)) return 0;
        int n = plat_movie_read(le32(e + 8), sub_txt, sizeof sub_txt - 1);
        if (n < 0) n = 0;
        sub_txt[n] = 0;
        sub_i = at; gap_lo = le32(e); gap_hi = at_end < next ? at_end : next;
        return sub_txt;
    }
    sub_i = -1; gap_lo = at >= 0 ? at_end : 0; gap_hi = next;
    return 0;
}
