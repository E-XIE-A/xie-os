// XIE PNG decoder + encoder. Plain C++ with no library: everything (inflate, CRC, Adler, filters) is written here.
// The decoder is written to survive hostile files: every length is checked before it is used, the picture size is
// limited, and no buffer is ever bigger than PNG_MAX_BYTES.
#pragma GCC optimize ("Os")
#include "gfx_png.h"

void* kmalloc(unsigned int size);      // kernel.cpp
void kfree(void* p);

static const char* g_err = "";
const char* png_error() { return g_err; }
static bool fail(const char* m) { g_err = m; return false; }   // remember the message, return false so callers can "return fail(..)"

// ---------------------------------------------------------------- checksums
// CRC-32 with a 16-entry table (two table steps per byte): small and fast enough.
static const unsigned int crc_tab[16] = {
    0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
    0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C };
unsigned int png_crc32(unsigned int crc, const unsigned char* p, unsigned int n) {
    crc = ~crc;
    for (unsigned int i = 0; i < n; i++) {
        crc ^= p[i];
        crc = crc_tab[crc & 15] ^ (crc >> 4);
        crc = crc_tab[crc & 15] ^ (crc >> 4);
    }
    return ~crc;
}
// Adler-32 (the checksum inside the zlib wrapper).
static unsigned int adler32(const unsigned char* p, unsigned int n) {
    unsigned int a = 1, b = 0;
    while (n) {
        unsigned int k = n < 5552 ? n : 5552;      // after 5552 bytes the sums could overflow, so reduce then
        n -= k;
        while (k--) { a += *p++; b += a; }
        a %= 65521; b %= 65521;
    }
    return (b << 16) | a;
}

// ---------------------------------------------------------------- inflate (RFC 1951)
struct Huff { unsigned short count[16]; unsigned short sym[288]; };   // canonical Huffman code: how many codes per length + symbols in order
struct Inf {
    const unsigned char* in; unsigned int inlen, inpos;   // compressed input and read position
    unsigned int bitbuf; int bitcnt;                      // bits read but not used yet
    unsigned char* out; unsigned int outcap, outpos;      // output buffer (also the 32 KB history window)
};
static const unsigned short lbase[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const unsigned char  lext[29]  = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const unsigned short dbase[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const unsigned char  dext[30]  = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };

// Reads n (0..16) bits, least significant first. Returns -1 when the input has run out.
static int getbits(Inf* s, int n) {
    unsigned int v = s->bitbuf;
    while (s->bitcnt < n) {
        if (s->inpos >= s->inlen) return -1;
        v |= (unsigned int)s->in[s->inpos++] << s->bitcnt;
        s->bitcnt += 8;
    }
    s->bitbuf = v >> n;
    s->bitcnt -= n;
    return (int)(v & ((1u << n) - 1));
}
// Reads one Huffman-coded symbol (bit by bit, canonical code walk). -1 = out of input, -2 = not a valid code.
static int decode(Inf* s, const Huff* h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; len++) {
        int b = getbits(s, 1);
        if (b < 0) return -1;
        code |= b;
        int count = h->count[len];
        if (code - count < first) return h->sym[index + (code - first)];
        index += count; first += count; first <<= 1; code <<= 1;
    }
    return -2;
}
// Builds the decoding tables from a list of code lengths. Returns 0 for a complete code, >0 incomplete, <0 over-subscribed.
static int construct(Huff* h, const unsigned char* length, int n) {
    for (int l = 0; l <= 15; l++) h->count[l] = 0;
    for (int i = 0; i < n; i++) h->count[length[i]]++;
    if (h->count[0] == n) return 0;
    int left = 1;
    for (int l = 1; l <= 15; l++) { left <<= 1; left -= h->count[l]; if (left < 0) return left; }
    unsigned short offs[16];
    offs[1] = 0;
    for (int l = 1; l < 15; l++) offs[l + 1] = (unsigned short)(offs[l] + h->count[l]);
    for (int i = 0; i < n; i++) if (length[i]) h->sym[offs[length[i]]++] = (unsigned short)i;
    return left;
}
// Decodes the literal/length + distance symbols of one compressed block. Every distance and every output position is bounds-checked.
static bool inf_codes(Inf* s, const Huff* lc, const Huff* dc) {
    for (;;) {
        int sym = decode(s, lc);
        if (sym < 0) return false;
        if (sym < 256) {
            if (s->outpos >= s->outcap) return false;
            s->out[s->outpos++] = (unsigned char)sym;
        } else if (sym == 256) {
            return true;
        } else {
            sym -= 257;
            if (sym >= 29) return false;
            int e = getbits(s, lext[sym]); if (e < 0) return false;
            unsigned int len = (unsigned int)(lbase[sym] + e);
            sym = decode(s, dc);
            if (sym < 0 || sym >= 30) return false;
            e = getbits(s, dext[sym]); if (e < 0) return false;
            unsigned int dist = (unsigned int)(dbase[sym] + e);
            if (dist > s->outpos) return false;                 // points before the start of the data
            if (len > s->outcap - s->outpos) return false;      // would run past the end of the output
            unsigned char* o = s->out + s->outpos;
            const unsigned char* f = o - dist;
            for (unsigned int i = 0; i < len; i++) o[i] = f[i]; // byte by byte on purpose: the copy may overlap itself
            s->outpos += len;
        }
    }
}
// Runs the whole deflate stream (stored, fixed and dynamic blocks). Returns true when the final block ended cleanly.
static bool inflate(Inf* s) {
    static const unsigned char order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
    int last;
    do {
        last = getbits(s, 1);
        int type = getbits(s, 2);
        if (last < 0 || type < 0) return false;
        if (type == 0) {                                           // stored block
            s->bitbuf = 0; s->bitcnt = 0;                          // skip to a byte boundary
            if (s->inlen - s->inpos < 4 || s->inpos > s->inlen) return false;
            unsigned int len = s->in[s->inpos] | (s->in[s->inpos + 1] << 8);
            unsigned int nlen = s->in[s->inpos + 2] | (s->in[s->inpos + 3] << 8);
            s->inpos += 4;
            if (len != (~nlen & 0xFFFF)) return false;
            if (len > s->inlen - s->inpos || len > s->outcap - s->outpos) return false;
            for (unsigned int i = 0; i < len; i++) s->out[s->outpos + i] = s->in[s->inpos + i];
            s->inpos += len; s->outpos += len;
        } else if (type == 1) {                                    // fixed Huffman codes
            Huff lc, dc; unsigned char l[288];
            int i = 0;
            for (; i < 144; i++) l[i] = 8;
            for (; i < 256; i++) l[i] = 9;
            for (; i < 280; i++) l[i] = 7;
            for (; i < 288; i++) l[i] = 8;
            construct(&lc, l, 288);
            for (i = 0; i < 30; i++) l[i] = 5;
            construct(&dc, l, 30);
            if (!inf_codes(s, &lc, &dc)) return false;
        } else if (type == 2) {                                    // dynamic Huffman codes: the code lengths come first
            int nlen = getbits(s, 5), ndist = getbits(s, 5), ncode = getbits(s, 4);
            if (nlen < 0 || ndist < 0 || ncode < 0) return false;
            nlen += 257; ndist += 1; ncode += 4;
            if (nlen > 286 || ndist > 30) return false;
            unsigned char lengths[320];
            Huff lc, dc, cc;
            int idx;
            for (idx = 0; idx < 19; idx++) lengths[idx] = 0;
            for (idx = 0; idx < ncode; idx++) { int v = getbits(s, 3); if (v < 0) return false; lengths[order[idx]] = (unsigned char)v; }
            if (construct(&cc, lengths, 19) != 0) return false;    // the code-length code must be complete
            idx = 0;
            while (idx < nlen + ndist) {
                int sym = decode(s, &cc);
                if (sym < 0) return false;
                if (sym < 16) lengths[idx++] = (unsigned char)sym;
                else {
                    int rep, val = 0;
                    if (sym == 16) { if (idx == 0) return false; val = lengths[idx - 1]; rep = getbits(s, 2); if (rep < 0) return false; rep += 3; }
                    else if (sym == 17) { rep = getbits(s, 3); if (rep < 0) return false; rep += 3; }
                    else { rep = getbits(s, 7); if (rep < 0) return false; rep += 11; }
                    if (idx + rep > nlen + ndist) return false;     // repeat would run past the table
                    while (rep--) lengths[idx++] = (unsigned char)val;
                }
            }
            if (lengths[256] == 0) return false;                    // no end-of-block code
            int err = construct(&lc, lengths, nlen);
            if (err < 0 || (err > 0 && nlen != lc.count[0] + lc.count[1])) return false;
            err = construct(&dc, lengths + nlen, ndist);
            if (err < 0 || (err > 0 && ndist != dc.count[0] + dc.count[1])) return false;
            if (!inf_codes(s, &lc, &dc)) return false;
        } else return false;
    } while (!last);
    return true;
}
// zlib wrapper: 2 header bytes, deflate data, Adler-32. Output must come to exactly outcap bytes.
static bool zlib_inflate(const unsigned char* in, unsigned int inlen, unsigned char* out, unsigned int outcap) {
    if (inlen < 6) return fail("zlib data too short");
    unsigned int cmf = in[0], flg = in[1];
    if ((cmf & 15) != 8 || (cmf >> 4) > 7 || ((cmf << 8) | flg) % 31 != 0 || (flg & 32)) return fail("bad zlib header");
    Inf s;
    s.in = in; s.inlen = inlen; s.inpos = 2; s.bitbuf = 0; s.bitcnt = 0;
    s.out = out; s.outcap = outcap; s.outpos = 0;
    if (!inflate(&s)) return fail("corrupt compressed data");
    if (s.outpos != outcap) return fail("picture data is the wrong size");
    if (inlen - s.inpos < 4) return fail("missing zlib checksum");
    const unsigned char* a = in + s.inpos;
    unsigned int want = ((unsigned)a[0] << 24) | (a[1] << 16) | (a[2] << 8) | a[3];
    if (want != adler32(out, outcap)) return fail("zlib checksum mismatch");
    return true;
}

// For other file types (PDF): unpacks zlib data of unknown size into out (at most outcap bytes).
// Returns how many bytes came out; a damaged or too long stream still gives what was unpacked before the problem.
unsigned int png_unzip(const unsigned char* in, unsigned int inlen, unsigned char* out, unsigned int outcap) {
    if (inlen < 3) return 0;
    unsigned int cmf = in[0], flg = in[1];
    if ((cmf & 15) != 8 || ((cmf << 8) | flg) % 31 != 0 || (flg & 32)) return 0;
    Inf s;
    s.in = in; s.inlen = inlen; s.inpos = 2; s.bitbuf = 0; s.bitcnt = 0;
    s.out = out; s.outcap = outcap; s.outpos = 0;
    inflate(&s);
    return s.outpos;
}

// ---------------------------------------------------------------- PNG decoder
struct Fmt {                           // what the header + PLTE + tRNS chunks told us
    int ct, depth, chan, bits;         // colour type, bit depth, samples per pixel, bits per pixel
    int pn;                            // palette entries
    unsigned char pal[768];
    unsigned char pa[256];             // palette alpha (tRNS)
    bool has_t; int tg, tr, tgc, tb;   // tRNS colour key for gray / RGB
};
static unsigned int be32(const unsigned char* p) { return ((unsigned)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]; }

// Reverses the PNG row filter in place. cur = this row (sb bytes), prev = the finished previous row, bpp = bytes per pixel (min 1).
static bool unfilter(unsigned char* cur, const unsigned char* prev, int sb, int bpp, int ft) {
    switch (ft) {
    case 0: break;
    case 1: for (int i = bpp; i < sb; i++) cur[i] = (unsigned char)(cur[i] + cur[i - bpp]); break;
    case 2: for (int i = 0; i < sb; i++) cur[i] = (unsigned char)(cur[i] + prev[i]); break;
    case 3:
        for (int i = 0; i < sb; i++) { int a = i >= bpp ? cur[i - bpp] : 0; cur[i] = (unsigned char)(cur[i] + ((a + prev[i]) >> 1)); }
        break;
    case 4:
        for (int i = 0; i < sb; i++) {
            int a = i >= bpp ? cur[i - bpp] : 0, b = prev[i], c = i >= bpp ? prev[i - bpp] : 0;
            int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p;
            int pr = (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
            cur[i] = (unsigned char)(cur[i] + pr);
        }
        break;
    default: return false;
    }
    return true;
}
// Reads sample number i of a row (works for 1, 2, 4, 8 and 16 bits; 16-bit gives the full 16-bit value).
static unsigned int sample(const unsigned char* row, int i, int depth) {
    if (depth == 8) return row[i];
    if (depth == 16) return (row[i * 2] << 8) | row[i * 2 + 1];
    int bit = i * depth;
    return (row[bit >> 3] >> (8 - depth - (bit & 7))) & ((1 << depth) - 1);
}
// Turns one unfiltered row into ARGB pixels. dst gets every "step"-th slot (step is 1 except for Adam7 passes). false = bad palette index.
static bool convert_row(const unsigned char* row, int npix, unsigned int* dst, int step, const Fmt* f) {
    int depth = f->depth, maxv = (1 << (depth > 8 ? 8 : depth)) - 1;
    for (int x = 0; x < npix; x++, dst += step) {
        unsigned int r, g, b, a = 255;
        switch (f->ct) {
        case 0: {
            unsigned int v = sample(row, x, depth);
            if (f->has_t && (int)v == f->tg) a = 0;
            g = depth == 16 ? v >> 8 : (depth == 8 ? v : v * 255 / (unsigned)maxv);
            r = b = g; break; }
        case 2: {
            unsigned int rr = sample(row, x * 3, depth), gg = sample(row, x * 3 + 1, depth), bb = sample(row, x * 3 + 2, depth);
            if (f->has_t && (int)rr == f->tr && (int)gg == f->tgc && (int)bb == f->tb) a = 0;
            if (depth == 16) { rr >>= 8; gg >>= 8; bb >>= 8; }
            r = rr; g = gg; b = bb; break; }
        case 3: {
            unsigned int i = sample(row, x, depth);
            if ((int)i >= f->pn) return fail("palette index out of range");
            r = f->pal[i * 3]; g = f->pal[i * 3 + 1]; b = f->pal[i * 3 + 2]; a = f->pa[i]; break; }
        case 4: {
            unsigned int v = sample(row, x * 2, depth), al = sample(row, x * 2 + 1, depth);
            if (depth == 16) { v >>= 8; al >>= 8; }
            r = g = b = v; a = al; break; }
        default: {
            unsigned int rr = sample(row, x * 4, depth), gg = sample(row, x * 4 + 1, depth), bb = sample(row, x * 4 + 2, depth), al = sample(row, x * 4 + 3, depth);
            if (depth == 16) { rr >>= 8; gg >>= 8; bb >>= 8; al >>= 8; }
            r = rr; g = gg; b = bb; a = al; }
        }
        *dst = (a << 24) | (r << 16) | (g << 8) | b;
    }
    return true;
}

unsigned int* png_decode(const unsigned char* d, unsigned int len, int* pw, int* ph) {
    static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
    g_err = "";
    if (pw) *pw = 0;
    if (ph) *ph = 0;
    if (!d || len < 8 + 25 + 12) { fail("not a PNG file"); return 0; }
    for (int i = 0; i < 8; i++) if (d[i] != sig[i]) { fail("not a PNG file"); return 0; }

    // ---- pass 1: walk the chunks, check every length, collect the header, palette and the size of the zlib data ----
    Fmt f;
    for (int i = 0; i < 768; i++) f.pal[i] = 0;
    for (int i = 0; i < 256; i++) f.pa[i] = 255;
    f.pn = 0; f.has_t = false; f.tg = f.tr = f.tgc = f.tb = 0;
    unsigned int W = 0, H = 0, pos = 8, zlen = 0, nidat = 0;
    int interlace = 0;
    const unsigned char* zfirst = 0;
    bool have_ihdr = false, have_end = false;
    while (!have_end) {
        if (len - pos < 12 || pos > len) { fail("file is cut short"); return 0; }
        unsigned int clen = be32(d + pos);
        const unsigned char* t = d + pos + 4;
        if (clen > len - pos - 12) { fail("chunk longer than the file"); return 0; }
        const unsigned char* c = t + 4;
        bool crit = (t[0] & 32) == 0;                 // critical chunks (upper-case first letter) must have a good CRC
        if (crit && png_crc32(0, t, clen + 4) != be32(c + clen)) { fail("chunk checksum mismatch"); return 0; }
        unsigned int tag = be32(t);
        if (!have_ihdr && tag != 0x49484452) { fail("IHDR must come first"); return 0; }
        if (tag == 0x49484452) {                      // IHDR
            if (have_ihdr || clen != 13) { fail("bad IHDR"); return 0; }
            W = be32(c); H = be32(c + 4);
            f.depth = c[8]; f.ct = c[9]; interlace = c[12];
            if (W < 1 || H < 1 || W > PNG_MAX_DIM || H > PNG_MAX_DIM) { fail("picture size not supported (max 4096x4096)"); return 0; }
            if (c[10] != 0 || c[11] != 0 || interlace > 1) { fail("unknown PNG method"); return 0; }
            bool okd = false;
            switch (f.ct) {
            case 0: f.chan = 1; okd = f.depth == 1 || f.depth == 2 || f.depth == 4 || f.depth == 8 || f.depth == 16; break;
            case 2: f.chan = 3; okd = f.depth == 8 || f.depth == 16; break;
            case 3: f.chan = 1; okd = f.depth == 1 || f.depth == 2 || f.depth == 4 || f.depth == 8; break;
            case 4: f.chan = 2; okd = f.depth == 8 || f.depth == 16; break;
            case 6: f.chan = 4; okd = f.depth == 8 || f.depth == 16; break;
            }
            if (!okd) { fail("colour type / bit depth not allowed"); return 0; }
            f.bits = f.chan * f.depth;
            have_ihdr = true;
        } else if (tag == 0x504C5445) {               // PLTE
            if (nidat || clen % 3 || clen == 0 || clen > 768) { fail("bad palette"); return 0; }
            f.pn = (int)(clen / 3);
            for (unsigned int i = 0; i < clen; i++) f.pal[i] = c[i];
        } else if (tag == 0x74524E53 && !nidat) {     // tRNS
            if (f.ct == 3) { if (clen > 256) { fail("bad tRNS"); return 0; } for (unsigned int i = 0; i < clen; i++) f.pa[i] = c[i]; }
            else if (f.ct == 0 && clen == 2) { f.has_t = true; f.tg = (c[0] << 8) | c[1]; if (f.depth < 16) f.tg &= (1 << f.depth) - 1; }
            else if (f.ct == 2 && clen == 6) {
                f.has_t = true; f.tr = (c[0] << 8) | c[1]; f.tgc = (c[2] << 8) | c[3]; f.tb = (c[4] << 8) | c[5];
                if (f.depth < 16) { f.tr &= 255; f.tgc &= 255; f.tb &= 255; }
            }
        } else if (tag == 0x49444154) {               // IDAT
            if (!nidat) zfirst = c;
            if (clen > len) { fail("bad IDAT"); return 0; }
            zlen += clen; nidat++;
            if (zlen > len) { fail("bad IDAT"); return 0; }
        } else if (tag == 0x49454E44) {               // IEND
            have_end = true;
        }
        pos += 12 + clen;
    }
    if (!nidat || !zlen) { fail("no picture data"); return 0; }
    if (f.ct == 3 && f.pn == 0) { fail("palette missing"); return 0; }

    // ---- sizes: how many bytes the filtered picture has, and how big the result is ----
    static const unsigned char xo[7] = { 0, 4, 0, 2, 0, 1, 0 }, yo[7] = { 0, 0, 4, 0, 2, 0, 1 };
    static const unsigned char xs[7] = { 8, 8, 4, 4, 2, 2, 1 }, ys[7] = { 8, 8, 8, 4, 4, 2, 2 };
    int npass = interlace ? 7 : 1;
    unsigned int raw = 0;
    for (int p = 0; p < npass; p++) {
        unsigned int pw2 = interlace ? (W > xo[p] ? (W - xo[p] + xs[p] - 1) / xs[p] : 0) : W;
        unsigned int ph2 = interlace ? (H > yo[p] ? (H - yo[p] + ys[p] - 1) / ys[p] : 0) : H;
        if (pw2 && ph2) raw += ph2 * (1 + (pw2 * (unsigned)f.bits + 7) / 8);
    }
    unsigned int outb = W * H * 4;
    unsigned int total = interlace ? raw + outb : (raw > outb + H ? raw : outb + H);
    if (raw > PNG_MAX_BYTES || outb > PNG_MAX_BYTES || total > PNG_MAX_BYTES) { fail("picture too big for memory"); return 0; }

    // ---- gather the zlib data (several IDAT chunks are joined into one buffer) ----
    const unsigned char* z = zfirst;
    unsigned char* zbuf = 0;
    if (nidat > 1) {
        zbuf = (unsigned char*)kmalloc(zlen);
        if (!zbuf) { fail("out of memory"); return 0; }
        unsigned int q = 8, n = 0;
        while (q + 12 <= len && n < zlen) {
            unsigned int cl = be32(d + q);
            if (cl > len - q - 12) break;
            if (be32(d + q + 4) == 0x49444154) { for (unsigned int i = 0; i < cl; i++) zbuf[n + i] = d[q + 8 + i]; n += cl; }
            q += 12 + cl;
        }
        z = zbuf;
    }

    // ---- inflate into the raw area. Non-interlaced pictures use ONE buffer: the filtered rows sit at the END of it and are turned into
    //      pixels from the start, so the pixels never catch up with rows not yet read (see docs/png.md). Adam7 uses two buffers. ----
    unsigned char* buf = (unsigned char*)kmalloc(interlace ? raw : total);
    unsigned int* out = 0;
    unsigned char* prev = 0;
    unsigned char* rawp = 0;
    bool ok = false;
    do {
        if (!buf) { fail("out of memory"); break; }
        if (interlace) { rawp = buf; out = (unsigned int*)kmalloc(outb); if (!out) { fail("out of memory"); break; } }
        else { rawp = buf + (total - raw); out = (unsigned int*)buf; }
        if (!zlib_inflate(z, zlen, rawp, raw)) break;
        unsigned int maxsb = (W * (unsigned)f.bits + 7) / 8;
        prev = (unsigned char*)kmalloc(maxsb + 8);
        if (!prev) { fail("out of memory"); break; }
        int bpp = (f.bits + 7) / 8;
        unsigned char* rp = rawp;
        ok = true;
        for (int p = 0; p < npass && ok; p++) {
            unsigned int pw2 = interlace ? (W > xo[p] ? (W - xo[p] + xs[p] - 1) / xs[p] : 0) : W;
            unsigned int ph2 = interlace ? (H > yo[p] ? (H - yo[p] + ys[p] - 1) / ys[p] : 0) : H;
            if (!pw2 || !ph2) continue;
            unsigned int sb = (pw2 * (unsigned)f.bits + 7) / 8;
            for (unsigned int i = 0; i < sb; i++) prev[i] = 0;
            for (unsigned int y = 0; y < ph2; y++) {
                if (!unfilter(rp + 1, prev, (int)sb, bpp, rp[0])) { fail("bad row filter"); ok = false; break; }
                for (unsigned int i = 0; i < sb; i++) prev[i] = rp[1 + i];
                unsigned int* dst = interlace ? out + (yo[p] + y * ys[p]) * W + xo[p] : out + y * W;
                if (!convert_row(rp + 1, (int)pw2, dst, interlace ? xs[p] : 1, &f)) { ok = false; break; }
                rp += 1 + sb;
            }
        }
    } while (0);
    if (zbuf) kfree(zbuf);
    if (prev) kfree(prev);
    if (interlace) { if (buf) kfree(buf); }
    if (!ok) { if (out) kfree(out); if (!interlace && buf && !out) kfree(buf); return 0; }
    if (pw) *pw = (int)W;
    if (ph) *ph = (int)H;
    return out;
}

// ---------------------------------------------------------------- PNG encoder
struct BitW { unsigned char* p; unsigned int pos, cap; unsigned int acc; int n; bool over; };   // writes bits least-significant first
static void putbits(BitW* b, unsigned int v, int n) {
    b->acc |= v << b->n; b->n += n;
    while (b->n >= 8) {
        if (b->pos < b->cap) b->p[b->pos++] = (unsigned char)b->acc; else b->over = true;
        b->acc >>= 8; b->n -= 8;
    }
}
static void putcode(BitW* b, unsigned int code, int n) {          // Huffman codes are sent most significant bit first
    unsigned int r = 0;
    for (int i = 0; i < n; i++) { r = (r << 1) | (code & 1); code >>= 1; }
    putbits(b, r, n);
}
static void put_lit(BitW* b, unsigned int s) {                    // a fixed-Huffman literal/length symbol
    if (s < 144) putcode(b, 0x30 + s, 8);
    else if (s < 256) putcode(b, 0x190 + s - 144, 9);
    else if (s < 280) putcode(b, s - 256, 7);
    else putcode(b, 0xC0 + s - 280, 8);
}
// zlib stream with one fixed-Huffman block and simple LZ77 (one hash candidate per position). Returns the size or 0 if it did not fit.
static unsigned int deflate_fixed(const unsigned char* in, unsigned int n, unsigned char* out, unsigned int cap) {
    int* head = (int*)kmalloc(8192 * sizeof(int));
    if (!head) return 0;
    for (int i = 0; i < 8192; i++) head[i] = -1;
    BitW b; b.p = out; b.pos = 0; b.cap = cap; b.acc = 0; b.n = 0; b.over = false;
    putbits(&b, 0x78 | (0x01 << 8), 16);                          // zlib header 78 01
    putbits(&b, 1, 1); putbits(&b, 1, 2);                         // last block, fixed Huffman
    unsigned int i = 0;
    while (i < n) {
        unsigned int best = 0, bdist = 0;
        if (i + 3 <= n) {
            unsigned int h = (((unsigned)in[i] << 16 | in[i + 1] << 8 | in[i + 2]) * 2654435761u) >> 19;
            int c = head[h];
            head[h] = (int)i;
            if (c >= 0 && i - (unsigned)c <= 32768) {
                unsigned int m = 0, lim = n - i < 258 ? n - i : 258;
                while (m < lim && in[c + m] == in[i + m]) m++;
                if (m >= 3) { best = m; bdist = i - (unsigned)c; }
            }
        }
        if (best >= 3) {
            int ls = 28; while (lbase[ls] > best) ls--;
            put_lit(&b, 257 + ls); putbits(&b, best - lbase[ls], lext[ls]);
            int ds = 29; while (dbase[ds] > bdist) ds--;
            putcode(&b, (unsigned)ds, 5); putbits(&b, bdist - dbase[ds], dext[ds]);
            for (unsigned int k = 1; k < best && i + k + 3 <= n; k++) {      // remember the skipped positions too
                unsigned int h = (((unsigned)in[i + k] << 16 | in[i + k + 1] << 8 | in[i + k + 2]) * 2654435761u) >> 19;
                head[h] = (int)(i + k);
            }
            i += best;
        } else { put_lit(&b, in[i]); i++; }
        if (b.over) break;
    }
    put_lit(&b, 256);
    putbits(&b, 0, 7);                                            // flush the last partial byte
    kfree(head);
    if (b.over || b.pos + 4 > cap) return 0;
    unsigned int ad = adler32(in, n);
    out[b.pos++] = (unsigned char)(ad >> 24); out[b.pos++] = (unsigned char)(ad >> 16); out[b.pos++] = (unsigned char)(ad >> 8); out[b.pos++] = (unsigned char)ad;
    return b.pos;
}
// zlib stream made only of "stored" (uncompressed) blocks.
static unsigned int deflate_stored(const unsigned char* in, unsigned int n, unsigned char* out) {
    unsigned int o = 0;
    out[o++] = 0x78; out[o++] = 0x01;
    unsigned int i = 0;
    do {
        unsigned int k = n - i > 65535 ? 65535 : n - i;
        out[o++] = (i + k >= n) ? 1 : 0;
        out[o++] = (unsigned char)k; out[o++] = (unsigned char)(k >> 8); out[o++] = (unsigned char)~k; out[o++] = (unsigned char)(~k >> 8);
        for (unsigned int j = 0; j < k; j++) out[o + j] = in[i + j];
        o += k; i += k;
    } while (i < n);
    unsigned int ad = adler32(in, n);
    out[o++] = (unsigned char)(ad >> 24); out[o++] = (unsigned char)(ad >> 16); out[o++] = (unsigned char)(ad >> 8); out[o++] = (unsigned char)ad;
    return o;
}
static void put32(unsigned char* p, unsigned int v) { p[0] = (unsigned char)(v >> 24); p[1] = (unsigned char)(v >> 16); p[2] = (unsigned char)(v >> 8); p[3] = (unsigned char)v; }

unsigned char* png_encode(const unsigned int* px, int w, int h, unsigned int* outlen) {
    if (outlen) *outlen = 0;
    if (!px || w < 1 || h < 1 || w > PNG_MAX_DIM || h > PNG_MAX_DIM) return 0;
    bool opaque = true;
    for (unsigned int i = 0, n = (unsigned)w * (unsigned)h; i < n; i++) if ((px[i] >> 24) != 255) { opaque = false; break; }
    int bpp = opaque ? 3 : 4;
    unsigned int sb = (unsigned)w * bpp, rawlen = (unsigned)h * (sb + 1);
    if (rawlen > PNG_MAX_BYTES) return 0;
    unsigned int zmax = rawlen + rawlen / 8 + 5 * (rawlen / 65535 + 1) + 64;
    unsigned char* raw = (unsigned char*)kmalloc(rawlen);
    unsigned char* rows = (unsigned char*)kmalloc(sb * 7 + 16);      // two plain rows + five filtered candidates
    unsigned char* out = (unsigned char*)kmalloc(8 + 25 + 8 + zmax + 12 + 12 + 16);
    unsigned char* result = 0;
    do {
        if (!raw || !rows || !out) break;
        unsigned char* cur = rows; unsigned char* prv = rows + sb; unsigned char* cand = rows + 2 * sb;
        for (unsigned int i = 0; i < sb; i++) prv[i] = 0;
        for (int y = 0; y < h; y++) {
            const unsigned int* s = px + (unsigned)y * (unsigned)w;
            for (int x = 0; x < w; x++) {
                unsigned int c = s[x];
                cur[x * bpp] = (unsigned char)(c >> 16); cur[x * bpp + 1] = (unsigned char)(c >> 8); cur[x * bpp + 2] = (unsigned char)c;
                if (bpp == 4) cur[x * 4 + 3] = (unsigned char)(c >> 24);
            }
            int bestf = 0; unsigned int bests = 0xFFFFFFFFu;
            for (int ft = 0; ft < 5; ft++) {                         // try every filter, keep the one with the smallest sum of |value|
                unsigned char* o = cand + ft * sb; unsigned int sum = 0;
                for (unsigned int i = 0; i < sb; i++) {
                    int a = i >= (unsigned)bpp ? cur[i - bpp] : 0, b = prv[i], c = i >= (unsigned)bpp ? prv[i - bpp] : 0, pr = 0;
                    if (ft == 1) pr = a; else if (ft == 2) pr = b; else if (ft == 3) pr = (a + b) >> 1;
                    else if (ft == 4) { int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p; pr = (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c); }
                    unsigned char v = (unsigned char)(cur[i] - pr);
                    o[i] = v; sum += v < 128 ? v : 256 - v;
                }
                if (sum < bests) { bests = sum; bestf = ft; }
            }
            unsigned char* rw = raw + (unsigned)y * (sb + 1);
            rw[0] = (unsigned char)bestf;
            for (unsigned int i = 0; i < sb; i++) rw[1 + i] = cand[bestf * sb + i];
            unsigned char* t = cur; cur = prv; prv = t;               // this row becomes the previous row
        }
        unsigned char* idat = out + 8 + 25 + 8;
        unsigned int zl = deflate_fixed(raw, rawlen, idat, zmax);
        unsigned int stored = rawlen + 5 * (rawlen / 65535 + 1) + 6;
        if (zl == 0 || zl >= stored) zl = deflate_stored(raw, rawlen, idat);
        static const unsigned char sig[8] = { 137, 80, 78, 71, 13, 10, 26, 10 };
        for (int i = 0; i < 8; i++) out[i] = sig[i];
        put32(out + 8, 13); out[12] = 'I'; out[13] = 'H'; out[14] = 'D'; out[15] = 'R';
        put32(out + 16, (unsigned)w); put32(out + 20, (unsigned)h);
        out[24] = 8; out[25] = opaque ? 2 : 6; out[26] = 0; out[27] = 0; out[28] = 0;
        put32(out + 29, png_crc32(0, out + 12, 17));
        put32(out + 33, zl); out[37] = 'I'; out[38] = 'D'; out[39] = 'A'; out[40] = 'T';
        put32(idat + zl, png_crc32(0, out + 37, zl + 4));
        unsigned char* e = idat + zl + 4;
        put32(e, 0); e[4] = 'I'; e[5] = 'E'; e[6] = 'N'; e[7] = 'D';
        put32(e + 8, png_crc32(0, e + 4, 4));
        unsigned int total = (unsigned int)(e + 12 - out);
        if (outlen) *outlen = total;
        result = out; out = 0;
    } while (0);
    if (raw) kfree(raw);
    if (rows) kfree(rows);
    if (out) kfree(out);
    return result;
}
