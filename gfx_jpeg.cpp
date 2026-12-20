// XIE baseline JPEG decoder. No libraries: everything (Huffman, dequantise, inverse DCT, colour conversion) is done here.
//
// How a JPEG is stored, in one paragraph: the picture is cut into 8x8 blocks. Each block was turned into 64 "frequency"
// numbers (DCT), divided by a quantisation table (so many become 0) and written with Huffman codes (short codes for
// common values). To decode we do it backwards: Huffman -> multiply by the table -> inverse DCT -> pixels (YCbCr) -> RGB.
#include "gfx_jpeg.h"

namespace {

const unsigned char zigzag[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };

struct Huff {
    unsigned short fast[512];          // codes of up to 9 bits in one lookup: (length << 8) | symbol, 0 = longer code
    int maxcode[18];                   // largest code of each length (-1 = none)
    int mincode[17];
    int valptr[17];
    unsigned char vals[256];
    bool present;
};
struct Comp { int id, h, v, tq, td, ta, pred; };

Huff ht[2][2];                         // [0 = DC, 1 = AC][table number]
unsigned short qt[4][64];              // quantisation tables, stored in zigzag order
Comp comp[3];
int ncomp, width, height, restart_interval;

// ---- bit reader ----
const unsigned char* bp;
const unsigned char* bend;
unsigned int bitbuf;
int bitcnt;
bool at_marker;

inline void fill() {
    while (bitcnt <= 24) {
        unsigned int b = 0;
        if (!at_marker && bp < bend) {
            b = *bp;
            if (b == 0xFF) {
                unsigned int b2 = (bp + 1 < bend) ? bp[1] : 0xD9;
                if (b2 == 0) bp += 2;                  // FF 00 is a stuffed FF byte
                else { at_marker = true; b = 0; }      // a real marker: feed zeros from now on
            } else bp++;
        }
        bitbuf |= b << (24 - bitcnt);
        bitcnt += 8;
    }
}
inline unsigned int peek(int n) { return bitbuf >> (32 - n); }
inline void drop(int n) { bitbuf <<= n; bitcnt -= n; }
inline int getbits(int n) { if (n == 0) return 0; fill(); int v = (int)peek(n); drop(n); return v; }
inline int extend(int v, int n) { return (n && v < (1 << (n - 1))) ? v - (1 << n) + 1 : v; }

inline int huff_decode(const Huff& h) {
    fill();
    unsigned int f = h.fast[peek(9)];
    if (f) { drop((int)(f >> 8)); return (int)(f & 255); }
    for (int l = 10; l <= 16; l++) {
        int c = (int)peek(l);
        if (h.maxcode[l] >= 0 && c <= h.maxcode[l]) { drop(l); return h.vals[h.valptr[l] + c - h.mincode[l]]; }
    }
    drop(16);
    return 0;                                          // broken data: pretend a zero
}

void build_huff(Huff& h, const unsigned char* counts, const unsigned char* syms) {
    for (int i = 0; i < 512; i++) h.fast[i] = 0;
    int k = 0, code = 0;
    for (int l = 1; l <= 16; l++) {
        h.valptr[l] = k;
        h.mincode[l] = code;
        for (int i = 0; i < counts[l - 1]; i++, k++, code++) {
            // a hostile file can claim more symbols than exist (max 256) or more codes of one length than fit (code must stay < 2^l):
            // either one would write outside the tables, so give up and leave the table empty/"not present"
            if (k >= 256 || code >= (1 << l)) { for (int q = 0; q < 512; q++) h.fast[q] = 0; for (int q = 1; q <= 16; q++) h.maxcode[q] = -1; h.present = false; return; }
            h.vals[k] = syms[k];
            if (l <= 9) {
                int first = code << (9 - l), n = 1 << (9 - l);
                for (int j = 0; j < n; j++) h.fast[first + j] = (unsigned short)((l << 8) | syms[k]);
            }
        }
        h.maxcode[l] = counts[l - 1] ? code - 1 : -1;
        code <<= 1;
    }
    h.present = true;
}

// ---- inverse DCT (the classic integer algorithm: two passes of an 8-point butterfly) ----
#define CB 13
#define P1 2
#define FIX_0_298631336 2446
#define FIX_0_390180644 3196
#define FIX_0_541196100 4433
#define FIX_0_765366865 6270
#define FIX_0_899976223 7373
#define FIX_1_175875602 9633
#define FIX_1_501321110 12299
#define FIX_1_847759065 15137
#define FIX_1_961570560 16069
#define FIX_2_053119869 16819
#define FIX_2_562915447 20995
#define FIX_3_072711026 25172
#define DESC(x, n) (((x) + (1 << ((n) - 1))) >> (n))

inline void idct_1d(const int* in, int stride, int* out, int ostride, int shift, bool rows) {
    (void)rows;
    int z2 = in[2 * stride], z3 = in[6 * stride];
    int z1 = (z2 + z3) * FIX_0_541196100;
    int tmp2 = z1 + z3 * (-FIX_1_847759065);
    int tmp3 = z1 + z2 * FIX_0_765366865;
    z2 = in[0]; z3 = in[4 * stride];
    int tmp0 = (z2 + z3) << CB, tmp1 = (z2 - z3) << CB;
    int tmp10 = tmp0 + tmp3, tmp13 = tmp0 - tmp3, tmp11 = tmp1 + tmp2, tmp12 = tmp1 - tmp2;
    tmp0 = in[7 * stride]; tmp1 = in[5 * stride]; tmp2 = in[3 * stride]; tmp3 = in[1 * stride];
    z1 = tmp0 + tmp3; z2 = tmp1 + tmp2; z3 = tmp0 + tmp2;
    int z4 = tmp1 + tmp3, z5 = (z3 + z4) * FIX_1_175875602;
    tmp0 *= FIX_0_298631336; tmp1 *= FIX_2_053119869; tmp2 *= FIX_3_072711026; tmp3 *= FIX_1_501321110;
    z1 *= -FIX_0_899976223; z2 *= -FIX_2_562915447; z3 *= -FIX_1_961570560; z4 *= -FIX_0_390180644;
    z3 += z5; z4 += z5;
    tmp0 += z1 + z3; tmp1 += z2 + z4; tmp2 += z2 + z3; tmp3 += z1 + z4;
    out[0 * ostride] = DESC(tmp10 + tmp3, shift); out[7 * ostride] = DESC(tmp10 - tmp3, shift);
    out[1 * ostride] = DESC(tmp11 + tmp2, shift); out[6 * ostride] = DESC(tmp11 - tmp2, shift);
    out[2 * ostride] = DESC(tmp12 + tmp1, shift); out[5 * ostride] = DESC(tmp12 - tmp1, shift);
    out[3 * ostride] = DESC(tmp13 + tmp0, shift); out[4 * ostride] = DESC(tmp13 - tmp0, shift);
}

inline unsigned char clamp8(int v) { return (unsigned char)(v < 0 ? 0 : v > 255 ? 255 : v); }

// coefficients (natural order, already multiplied by the quantisation table) -> 8x8 samples in dst (row stride "stride")
void idct_block(const int* coef, unsigned char* dst, int stride) {
    int ws[64];
    for (int c = 0; c < 8; c++) idct_1d(coef + c, 8, ws + c, 8, CB - P1, false);          // columns
    for (int r = 0; r < 8; r++) {
        int row[8];
        idct_1d(ws + r * 8, 1, row, 1, CB + P1 + 3, true);                                // rows
        for (int i = 0; i < 8; i++) dst[r * stride + i] = clamp8(row[i] + 128);
    }
}

// decodes one 8x8 block of component c into dst
void decode_block(Comp& c, unsigned char* dst, int stride) {
    int coef[64];
    for (int i = 0; i < 64; i++) coef[i] = 0;
    const unsigned short* q = qt[c.tq];
    int s = huff_decode(ht[0][c.td]);
    if (s > 15) s = 15;                                // a DC size is at most 11 in a valid file; never let a broken file shift by 255
    int diff = s ? extend(getbits(s), s) : 0;
    c.pred += diff;
    coef[0] = c.pred * q[0];
    bool ac = false;
    const Huff& acT = ht[1][c.ta];
    for (int k = 1; k < 64;) {
        int rs = huff_decode(acT);
        int r = rs >> 4, sz = rs & 15;
        if (sz == 0) { if (r == 15) { k += 16; continue; } break; }
        k += r;
        if (k > 63) break;
        coef[zigzag[k]] = extend(getbits(sz), sz) * q[k];
        ac = true;
        k++;
    }
    if (!ac) {                                         // only a DC value: the whole block is one flat grey
        unsigned char v = clamp8(DESC(coef[0], 3) + 128);
        for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) dst[y * stride + x] = v;
        return;
    }
    idct_block(coef, dst, stride);
}

inline unsigned int u16(const unsigned char* p) { return ((unsigned int)p[0] << 8) | p[1]; }

}  // namespace

bool jpeg_decode(const unsigned char* data, unsigned int len, unsigned int* out, int stride, int max_w, int max_h, int* w_out, int* h_out) {
    if (len < 4 || data[0] != 0xFF || data[1] != 0xD8) return false;
    for (int a = 0; a < 2; a++) for (int b = 0; b < 2; b++) ht[a][b].present = false;
    ncomp = 0; width = height = 0; restart_interval = 0;
    const unsigned char* p = data + 2;
    const unsigned char* end = data + len;
    bool got_sof = false;
    while (p + 4 <= end) {
        if (p[0] != 0xFF) { p++; continue; }
        unsigned int m = p[1];
        if (m == 0xFF) { p++; continue; }
        if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { p += 2; continue; }
        if (m == 0xD9) break;
        unsigned int seglen = u16(p + 2);
        const unsigned char* seg = p + 4;
        const unsigned char* segend = p + 2 + seglen;
        if (seglen < 2 || segend > end) return false;                    // (a hostile length of 0 or 1 would make us re-read the same bytes forever / read outside)
        long seglen_left = (long)(segend - seg);                         // bytes of payload: every marker below must check it before reading
        if (m == 0xC0 || m == 0xC1) {                                   // frame header (baseline / extended sequential)
            if (seglen_left < 6 || seg[0] != 8) return false;
            height = (int)u16(seg + 1); width = (int)u16(seg + 3); ncomp = seg[5];
            if (ncomp != 1 && ncomp != 3) return false;
            if (seglen_left < 6 + 3 * ncomp) return false;
            for (int i = 0; i < ncomp; i++) {
                comp[i].id = seg[6 + i * 3]; comp[i].h = seg[7 + i * 3] >> 4; comp[i].v = seg[7 + i * 3] & 15; comp[i].tq = seg[8 + i * 3] & 3;
                if (comp[i].h < 1 || comp[i].h > 2 || comp[i].v < 1 || comp[i].v > 2) return false;
            }
            got_sof = true;
        } else if (m == 0xC2 || m == 0xC3 || (m >= 0xC5 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC)) {
            return false;                                               // progressive, lossless, arithmetic: not supported
        } else if (m == 0xC4) {                                         // Huffman tables
            const unsigned char* s = seg;
            while (s + 17 <= segend) {
                int cls = s[0] >> 4, id = s[0] & 15;
                int total = 0;
                for (int i = 0; i < 16; i++) total += s[1 + i];
                if (cls > 1 || id > 1 || total > 256 || s + 17 + total > segend) return false;
                build_huff(ht[cls][id], s + 1, s + 17);
                s += 17 + total;
            }
        } else if (m == 0xDB) {                                         // quantisation tables
            const unsigned char* s = seg;
            while (s < segend) {
                int pq = s[0] >> 4, id = s[0] & 3;
                s++;
                if (segend - s < (pq ? 128 : 64)) return false;
                for (int i = 0; i < 64; i++) {
                    if (pq) { qt[id][i] = (unsigned short)u16(s); s += 2; } else qt[id][i] = *s++;
                }
            }
        } else if (m == 0xDD) {
            if (seglen_left < 2) return false;
            restart_interval = (int)u16(seg);
        } else if (m == 0xDA) {                                         // start of scan: the picture data follows
            if (!got_sof || seglen_left < 1 + 2 * ncomp || seg[0] != ncomp) return false;
            for (int i = 0; i < ncomp; i++) {
                int cid = seg[1 + i * 2], tabs = seg[2 + i * 2];
                int idx = -1;
                for (int k = 0; k < ncomp; k++) if (comp[k].id == cid) idx = k;
                if (idx < 0) return false;
                if (idx != i) { Comp t = comp[idx]; comp[idx] = comp[i]; comp[i] = t; }
                comp[i].td = (tabs >> 4) & 1; comp[i].ta = tabs & 1;
            }
            if (width <= 0 || height <= 0 || width > max_w || height > max_h) return false;
            for (int i = 0; i < ncomp; i++) if (!ht[0][comp[i].td].present || !ht[1][comp[i].ta].present) return false;
            int hmax = 1, vmax = 1;
            for (int i = 0; i < ncomp; i++) { if (comp[i].h > hmax) hmax = comp[i].h; if (comp[i].v > vmax) vmax = comp[i].v; }
            int mw = 8 * hmax, mh = 8 * vmax;
            int mcux = (width + mw - 1) / mw, mcuy = (height + mh - 1) / mh;
            bp = segend; bend = end; bitbuf = 0; bitcnt = 0; at_marker = false;
            for (int i = 0; i < ncomp; i++) comp[i].pred = 0;
            static unsigned char blk[3][16 * 16];
            int count = 0;
            for (int my = 0; my < mcuy; my++) {
                for (int mx = 0; mx < mcux; mx++) {
                    if (restart_interval && count == restart_interval) {          // restart marker: realign and reset predictions
                        count = 0; bitbuf = 0; bitcnt = 0;
                        if (at_marker) { at_marker = false; }
                        while (bp + 1 < bend && !(bp[0] == 0xFF && bp[1] >= 0xD0 && bp[1] <= 0xD7)) bp++;
                        if (bp + 1 < bend) bp += 2;
                        for (int i = 0; i < ncomp; i++) comp[i].pred = 0;
                    }
                    count++;
                    for (int ci = 0; ci < ncomp; ci++) {
                        Comp& c = comp[ci];
                        int bw = c.h * 8;
                        for (int by = 0; by < c.v; by++) for (int bx = 0; bx < c.h; bx++)
                            decode_block(c, blk[ci] + by * 8 * bw + bx * 8, bw);
                    }
                    // colour conversion of this MCU
                    for (int y = 0; y < mh; y++) {
                        int py = my * mh + y;
                        if (py >= height) break;
                        unsigned int* row = out + py * stride;
                        for (int x = 0; x < mw; x++) {
                            int px = mx * mw + x;
                            if (px >= width) break;
                            int Y = blk[0][(y * comp[0].v / vmax) * (comp[0].h * 8) + (x * comp[0].h / hmax)];
                            if (ncomp == 1) { row[px] = ((unsigned)Y << 16) | ((unsigned)Y << 8) | (unsigned)Y; continue; }
                            int cb = blk[1][(y * comp[1].v / vmax) * (comp[1].h * 8) + (x * comp[1].h / hmax)] - 128;
                            int cr = blk[2][(y * comp[2].v / vmax) * (comp[2].h * 8) + (x * comp[2].h / hmax)] - 128;
                            int r = Y + ((91881 * cr) >> 16);
                            int g = Y - ((22554 * cb + 46802 * cr) >> 16);
                            int b = Y + ((116130 * cb) >> 16);
                            row[px] = ((unsigned)clamp8(r) << 16) | ((unsigned)clamp8(g) << 8) | (unsigned)clamp8(b);
                        }
                    }
                }
            }
            *w_out = width; *h_out = height;
            return true;
        }
        p = segend;
    }
    return false;
}
