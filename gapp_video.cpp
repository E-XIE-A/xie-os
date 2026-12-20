// XIE Video Editor (gapp_video): cut, arrange and export .xvd videos. Full description: docs/video-editor.md
//
// The big picture, for a beginner:
//   * A PROJECT is an ordered list of video CLIPS (each is a piece of a .xvd file), some TITLE overlays and some AUDIO clips.
//   * The video track has no gaps: clip 2 starts where clip 1 ends (minus an optional "crossfade" overlap).
//   * render() makes ONE picture of the finished movie for a given time. The preview and the export both use it.
//   * mix_chunk() makes the SOUND of the finished movie (22050 Hz stereo). The preview plays it through audio_play_feed(),
//     the export writes it into the new file.
//   * Exporting writes a new .xvd: header, JPEG pictures (made by our own small JPEG encoder), index, sound.
//   * Long jobs (preview playing, export) run in small slices inside the draw function, which re-marks its own area as
//     "dirty" so the desktop calls it again on the next loop. That way the mouse and other windows stay alive.
// All big buffers come from kmalloc (only while the window is open); the static data here is small.
// Size matters (the kernel image has a budget): everything is compiled for size, except the pixel loops (marked "fast" below).
#pragma GCC optimize ("Os")
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"
#include "gfx_audio.h"
#include "gfx_fat.h"
#include "gfx_jpeg.h"
#include "gfx_video.h"

extern volatile unsigned int ticks;                 // 100 per second
void* kmalloc(unsigned int size);
void kfree(void* p);
#ifdef UAPP_BUILD
extern const unsigned char gfx_font_aa_reg[95 * 64];
static const unsigned char* gfx_font_bits(unsigned char ch) {           // the 8x16 font as bits, made from the anti-aliased font (the sound-proof box has no VGA ROM)
    static unsigned char g[16];
    for (int r = 0; r < 16; r++) g[r] = 0;
    if (ch >= 32 && ch < 127) for (int r = 0; r < 16; r++) for (int c = 0; c < 8; c++) {
        unsigned char b = gfx_font_aa_reg[(ch - 32) * 64 + r * 4 + (c >> 1)]; unsigned al = (c & 1) ? (b & 15) : (b >> 4);
        if (al >= 8) g[r] |= (unsigned char)(0x80 >> c);
    }
    return g;
}
#else
const unsigned char* gfx_font_bits(unsigned char ch);   // gfx.cpp: the 8x16 font as bits
#endif

// ------------------------------------------------------------------ sizes and layout (client area 900 x 600)
#define PW 900
#define PH 600
#define MAXC 24            // video clips
#define MAXT 12            // titles
#define MAXA 12            // audio clips
#define MAXF 24            // different source files used by the project
#define MAXU 16            // undo steps
#define MAXBIN 60
#define AR 22050           // sample rate of the mixed sound
#define MAXFRAMES 3000     // longest export (frames)
#define CB_MAX 0x40000     // biggest compressed picture (same limit as the player)
#define TW 80              // clip thumbnail size
#define TH 45

#define PV_X 206
#define PV_Y 32
#define PV_W 480
#define PV_H 270
#define TLX 44             // timeline: left edge of the tracks (the label column is to the left)
#define TLW 852
#define RUL_Y 364
#define VT_Y 386
#define VT_H 66
#define TT_Y 456
#define TT_H 28
#define AT_Y 488
#define AT_H 38
#define SB_Y 534
#define INS_X 692
#define INS_Y 32

// colours
#define C_BG    0x0B1A30
#define C_PANEL 0x12284A
#define C_EDGE  0x2A4A78
#define C_TXT   0xDCE8F8
#define C_DIM   0x8CA6C6
#define C_ACC   0x4AA8F8
#define C_SEL   0xFFE060

// ------------------------------------------------------------------ data model
struct MFile {                 // one source file (video .xvd or sound .wav) that the project uses, with its header facts
    char name[40]; unsigned cl, size; int wav;
    int w, h, fps; unsigned frames, idx_off;      // video: size, speed, number of pictures, where the picture index starts
    unsigned aoff, alen, rate; int chans;         // sound: where the PCM data starts, its length in bytes, sample rate, channels
    FatCursor vc, ac;                             // read positions (video pictures / sound)
};
struct Clip  { int m, in, len, speed, fin, fout, xf, vol, filt; };       // m = MFile number; in/len = source ms; speed 50/100/200 (%); fades ms; xf = crossfade with the previous clip (ms); vol %; filter 0..6
struct Title { int start, dur, scale, col, pos; char text[32]; };       // overlay text on the video
struct ACl   { int m, start, in, len, vol; };                           // sound clip on the audio track
struct Proj  { int nc, nt, na; Clip c[MAXC]; Title t[MAXT]; ACl a[MAXA]; };   // the whole project (this is what undo copies)

static Proj P, P0;                   // the project, and a copy taken when a drag starts (to see if it changed)
static MFile mf[MAXF];
static int nmf = 0;
static int cs[MAXC], cd[MAXC], ce[MAXC], cxf[MAXC];   // per clip: start on the timeline, length, end, effective crossfade (ms)
static int total = 0;                // length of the movie in ms
static int pw = 480, ph_ = 270, pfps = 15;   // picture size and speed of the project (taken from the first clip)
static int ph = 0;                   // playhead (ms)
static int sel_k = 0, sel_i = 0;     // selection: kind 0 none, 1 video clip, 2 title, 3 audio clip; and its number
static int pps_tab[5] = { 10, 20, 40, 80, 160 };
static int zoom = 2, scr = 0;        // timeline zoom (index into pps_tab) and the time at its left edge (ms)
static int ver = 1;                  // changes with every edit (so the preview knows to redraw)
static char g_name[28] = "myvideo";  // project / export name
static int  g_focus = 0;             // 0 none, 1 name field, 2 title text field
static char msg_t[72]; static unsigned msg_tk = 0;

static bool g_open = false, g_ok = false;
static int g_cx = 0, g_cy = 0;       // where the client area is on screen (set by every draw)
static unsigned *g_p, *g_b, *g_src, *g_th;       // buffers: preview/export picture, second picture (crossfade), scratch, thumbnails
static unsigned char *g_cb, *g_jb, *g_aux;       // compressed picture in, compressed picture out, sound scratch
static unsigned *g_idx;                          // picture index while exporting
static Proj *ust, *rst; static int un = 0, rn = 0;       // undo / redo stacks
static int thkey[MAXC];

// bin (list of files on the drive)
struct Bin { char name[64]; unsigned cl, size; };
static Bin* bin; static int nbin = 0, bin_sc = 0, bin_sel = -1, bin_tab = 0;

// playback
static bool g_play = false, g_feeding = false;
static int play_base = 0; static unsigned play_tk = 0;
static int pv_fr = -1, pv_ver = 0;       // what the preview picture currently shows

// exporting
struct Exp { int st, k, n, q; unsigned pos, idxoff, aoff, asamp, atotal; FatWriter w; char name[64]; };
static Exp X;                                   // st: 0 idle, 1 pictures, 2 sound

// dragging in the timeline
enum { D_NONE, D_SCRUB, D_MOVE, D_TRIML, D_TRIMR, D_TMOVE, D_TL, D_TR, D_AMOVE, D_AL, D_AR, D_SCROLL };
static int dmode = D_NONE, dx0 = 0, ddx = 0, ddrop = 0;
static Clip dclip; static Title dtit; static ACl daud;

// ------------------------------------------------------------------ tiny helpers
// length of a text
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
// copies at most n-1 characters and always ends with 0
static void scpy(char* d, const char* s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
// appends a text (and a 0 after it), returns the new end
static char* put_str(char* o, const char* s) { while (*s) *o++ = *s++; *o = 0; return o; }
// appends a whole number (and a 0 after it), returns the new end
static char* put_int(char* o, int v) { if (v < 0) { *o++ = '-'; v = -v; } char t[12]; int n = 0; do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v); while (n) *o++ = t[--n]; *o = 0; return o; }
// reads a whole number and moves the pointer behind it
static int rd_int(const char*& p) { while (*p == ' ') p++; int s = 1; if (*p == '-') { s = -1; p++; } int v = 0; while (*p >= '0' && *p <= '9') v = v * 10 + (*p++ - '0'); return v * s; }
static char low(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
// does the name end with the given extension (ignoring upper/lower case)?
static bool ends_ci(const char* s, const char* e) { int a = slen(s), b = slen(e); if (a < b) return false; for (int i = 0; i < b; i++) if (low(s[a - b + i]) != e[i]) return false; return true; }
static bool same_ci(const char* a, const char* b) { while (*a && low(*a) == low(*b)) { a++; b++; } return *a == *b; }
static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static int iclamp(int v, int a, int b) { return v < a ? a : (v > b ? b : v); }
static unsigned u32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24); }
// writes a time like 1:05.30 (minutes:seconds.hundredths)
static void fmt_time(char* o, int ms) { if (ms < 0) ms = 0; int s = ms / 1000; o = put_int(o, s / 60); *o++ = ':'; *o++ = (char)('0' + (s % 60) / 10); *o++ = (char)('0' + s % 10); *o++ = '.'; *o++ = (char)('0' + (ms % 1000) / 100); *o++ = (char)('0' + (ms % 100) / 10); *o = 0; }
// shows a short message in the top bar for a few seconds
static void msg(const char* s) { scpy(msg_t, s, 72); msg_tk = ticks; }

// ------------------------------------------------------------------ source files (header facts)
// finds (or reads the header of) a source file and returns its MFile number, or -1 if it is not a usable file
static int mf_get(const char* name, unsigned cl, unsigned size, int wav) {
    for (int i = 0; i < nmf; i++) if (mf[i].wav == wav && same_ci(mf[i].name, name)) return i;
    if (nmf >= MAXF) { msg("Too many different files in one project"); return -1; }
    MFile& f = mf[nmf];
    char* z = (char*)&f; for (unsigned i = 0; i < sizeof(f); i++) z[i] = 0;
    scpy(f.name, name, 40); f.cl = cl; f.size = size; f.wav = wav;
    unsigned char h[64]; FatCursor c = { 0, 0, 0 };
    if (fat_read(&c, cl, size, 0, h, 64) < 44) return -1;
    if (!wav) {
        if (u32(h) != 0x44495658) return -1;                              // "XVID"
        f.w = h[4] | (h[5] << 8); f.h = h[6] | (h[7] << 8); f.fps = h[8] | (h[9] << 8); f.frames = u32(h + 12);
        f.aoff = u32(h + 16); f.alen = u32(h + 20); f.rate = u32(h + 24); f.chans = (int)u32(h + 28); f.idx_off = u32(h + 32);
        if (f.w < 8 || f.h < 8 || f.w > VID_MAX_W || f.h > VID_MAX_H || f.fps < 1 || f.fps > 60 || f.frames == 0) return -1;
        if (f.aoff >= size) f.alen = 0;
        else if (f.aoff + f.alen > size) f.alen = size - f.aoff;
        if (f.rate < 5000 || f.rate > 44100 || (f.chans != 1 && f.chans != 2)) f.alen = 0;
    } else {
        if (u32(h) != 0x46464952 || u32(h + 8) != 0x45564157) return -1;   // "RIFF" ... "WAVE"
        unsigned off = 12; int fmt = 0, bits = 0;
        for (int g = 0; g < 12 && off + 8 <= size; g++) {
            unsigned char ch[24]; FatCursor c2 = { 0, 0, 0 };
            if (fat_read(&c2, cl, size, off, ch, 24) < 8) break;
            unsigned id = u32(ch), len = u32(ch + 4);
            if (id == 0x20746D66 && len >= 16) { fmt = ch[8] | (ch[9] << 8); f.chans = ch[10] | (ch[11] << 8); f.rate = u32(ch + 12); bits = ch[22] | (ch[23] << 8); }
            else if (id == 0x61746164) { f.aoff = off + 8; f.alen = len; break; }
            off += 8 + len + (len & 1);
        }
        if (f.aoff + f.alen > size) f.alen = size > f.aoff ? size - f.aoff : 0;
        if (fmt != 1 || bits != 16 || (f.chans != 1 && f.chans != 2) || f.rate < 5000 || f.rate > 44100 || f.alen < 64) return -1;
    }
    return nmf++;
}
// length of a source file in milliseconds
static int mf_ms(int m) {
    MFile& f = mf[m];
    if (!f.wav) return (int)(f.frames * 1000 / (unsigned)f.fps);
    unsigned bps = f.rate * f.chans * 2;
    return (int)((f.alen / bps) * 1000 + (f.alen % bps) * 1000 / bps);
}

// ------------------------------------------------------------------ timeline layout
// works out where every video clip starts/ends on the timeline (clip i begins where clip i-1 ends, minus the crossfade overlap)
static void relayout() {
    for (int i = 0; i < P.nc; i++) {
        Clip& c = P.c[i];
        cd[i] = c.len * 100 / c.speed;
        int x = 0;
        if (i > 0) { x = imin(c.xf, imin(cd[i - 1], cd[i]) / 2); if (x < 0) x = 0; }
        cxf[i] = x;
        cs[i] = i ? ce[i - 1] - x : 0;
        ce[i] = cs[i] + cd[i];
    }
    total = P.nc ? ce[P.nc - 1] : 0;
    ver++;
}
// first frame boundary at or before the time
static int snap_ms(int ms) { return (int)((long)(ms * pfps / 1000) * 1000 / pfps); }

// ------------------------------------------------------------------ picture rendering
#pragma GCC push_options
#pragma GCC optimize ("O2")      // fast: loops over every pixel
// fills a picture with black
static void black(unsigned* d) { for (int i = 0; i < pw * ph_; i++) d[i] = 0; }
// blends picture colours a and b (t = 0..256: 0 gives a, 256 gives b)
static inline unsigned mixpx(unsigned a, unsigned b, int t) {
    unsigned rb = (((a & 0xFF00FF) * (unsigned)(256 - t) + (b & 0xFF00FF) * (unsigned)t) >> 8) & 0xFF00FF;
    unsigned g = (((a & 0x00FF00) * (unsigned)(256 - t) + (b & 0x00FF00) * (unsigned)t) >> 8) & 0x00FF00;
    return rb | g;
}
// reads picture number fr of a video file, decodes it and stretches it to the project size into dst (pw x ph_)
static bool decode_frame(MFile& f, unsigned fr, unsigned* dst) {
    if (fr >= f.frames) fr = f.frames - 1;
    unsigned char ix[8];
    if (fat_read(&f.vc, f.cl, f.size, f.idx_off + fr * 4, ix, 8) != 8) return false;
    unsigned a = u32(ix), b = u32(ix + 4);
    if (b <= a || b - a > CB_MAX || b > f.size) return false;
    if (fat_read(&f.vc, f.cl, f.size, a, g_cb, b - a) != (int)(b - a)) return false;
    int w, h;
    if (f.w == pw && f.h == ph_) return jpeg_decode(g_cb, b - a, dst, pw, VID_MAX_W, VID_MAX_H, &w, &h);
    if (!jpeg_decode(g_cb, b - a, g_src, VID_MAX_W, VID_MAX_W, VID_MAX_H, &w, &h)) return false;
    for (int y = 0; y < ph_; y++) {                         // different size: stretch (nearest neighbour)
        const unsigned* s = g_src + (y * h / ph_) * VID_MAX_W;
        for (int x = 0; x < pw; x++) dst[y * pw + x] = s[x * w / pw];
    }
    return true;
}
static inline int cl8(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }
// applies a clip filter to the whole picture: 1 brighter, 2 darker, 3 grey, 4 invert, 5 sepia, 6 blur
static void apply_filter(unsigned* b, int f) {
    int n = pw * ph_;
    if (f == 6) {                                           // blur-lite: 3 pixel average sideways into g_src, then up/down back
        for (int y = 0; y < ph_; y++) for (int x = 0; x < pw; x++) {
            unsigned a = b[y * pw + (x ? x - 1 : x)], c = b[y * pw + x], d = b[y * pw + (x < pw - 1 ? x + 1 : x)];
            unsigned r = (((a >> 16 & 255) + (c >> 16 & 255) + (d >> 16 & 255)) * 85) >> 8, g = (((a >> 8 & 255) + (c >> 8 & 255) + (d >> 8 & 255)) * 85) >> 8, bl = (((a & 255) + (c & 255) + (d & 255)) * 85) >> 8;
            g_src[y * pw + x] = (r << 16) | (g << 8) | bl;
        }
        for (int y = 0; y < ph_; y++) for (int x = 0; x < pw; x++) {
            unsigned a = g_src[(y ? y - 1 : y) * pw + x], c = g_src[y * pw + x], d = g_src[(y < ph_ - 1 ? y + 1 : y) * pw + x];
            unsigned r = (((a >> 16 & 255) + (c >> 16 & 255) + (d >> 16 & 255)) * 85) >> 8, g = (((a >> 8 & 255) + (c >> 8 & 255) + (d >> 8 & 255)) * 85) >> 8, bl = (((a & 255) + (c & 255) + (d & 255)) * 85) >> 8;
            b[y * pw + x] = (r << 16) | (g << 8) | bl;
        }
        return;
    }
    for (int i = 0; i < n; i++) {
        unsigned p = b[i]; int r = p >> 16 & 255, g = p >> 8 & 255, bl = p & 255;
        if (f == 1) { r = cl8(r + 40); g = cl8(g + 40); bl = cl8(bl + 40); }
        else if (f == 2) { r = cl8(r - 40); g = cl8(g - 40); bl = cl8(bl - 40); }
        else if (f == 4) { r = 255 - r; g = 255 - g; bl = 255 - bl; }
        else if (f == 3 || f == 5) {
            int y = (77 * r + 150 * g + 29 * bl) >> 8;
            if (f == 3) { r = g = bl = y; } else { r = cl8((y * 282 >> 8) + 18); g = cl8((y * 243 >> 8) + 6); bl = cl8(y * 190 >> 8); }
        }
        b[i] = ((unsigned)r << 16) | ((unsigned)g << 8) | (unsigned)bl;
    }
}
// fade/crossfade volume of clip i at lt ms after its start (0..256); with_x = also include the crossfade ramps (sound only)
static int ramp(int i, int lt, bool with_x) {
    Clip& c = P.c[i]; int g = 256, rem = cd[i] - lt;
    if (c.fin > 0 && lt < c.fin) g = g * lt / c.fin;
    if (c.fout > 0 && rem < c.fout) g = g * rem / c.fout;
    if (with_x) {
        if (i > 0 && cxf[i] > 0 && lt < cxf[i]) g = g * lt / cxf[i];
        if (i + 1 < P.nc && cxf[i + 1] > 0 && rem < cxf[i + 1]) g = g * rem / cxf[i + 1];
    }
    return g < 0 ? 0 : g;
}
// the picture of clip i at timeline time t, with filter and fade, into dst
static void clip_image(int i, int t, unsigned* dst) {
    Clip& c = P.c[i]; MFile& f = mf[c.m];
    int lt = imax(0, t - cs[i]);
    int sms = c.in + lt * c.speed / 100;                    // time inside the source file (speed 2x skips pictures, 0.5x repeats them)
    if (!decode_frame(f, (unsigned)(sms * f.fps / 1000), dst)) black(dst);
    if (c.filt) apply_filter(dst, c.filt);
    int g = ramp(i, lt, false);
    if (g < 256) for (int k = 0; k < pw * ph_; k++) dst[k] = mixpx(0, dst[k], g);       // fade to black
}
// draws one letter of the 8x16 font, s times bigger, into a picture
static void glyph_buf(unsigned* b, int x0, int y0, int ch, int s, unsigned col) {
    const unsigned char* g = gfx_font_bits((unsigned char)ch);
    for (int r = 0; r < 16; r++) for (int k = 0; k < 8; k++) if (g[r] & (0x80 >> k))
        for (int yy = 0; yy < s; yy++) { int y = y0 + r * s + yy; if (y < 0 || y >= ph_) continue;
            for (int xx = 0; xx < s; xx++) { int x = x0 + k * s + xx; if (x >= 0 && x < pw) b[y * pw + x] = col; } }
}
static const unsigned TCOL[8] = { 0xFFFFFF, 0xFFE040, 0xFF5050, 0x50E060, 0x40E0F0, 0x6090FF, 0xFF70E0, 0x000000 };
static const char* const POSN[9] = { "Top L", "Top", "Top R", "Left", "Middle", "Right", "Bot L", "Bottom", "Bot R" };
// draws a title overlay (with a dark shadow) into the picture
static void draw_title(unsigned* b, const Title& t) {
    int n = slen(t.text), s = t.scale, tw = n * 8 * s, th = 16 * s, col = t.pos % 3, row = t.pos / 3;
    int x = col == 0 ? 8 : (col == 1 ? (pw - tw) / 2 : pw - tw - 8), y = row == 0 ? 8 : (row == 1 ? (ph_ - th) / 2 : ph_ - th - 10);
    int sh = (s + 1) / 2;
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++) glyph_buf(b, x + i * 8 * s + (pass ? 0 : sh), y + (pass ? 0 : sh), (unsigned char)t.text[i], s, pass ? TCOL[t.col & 7] : (t.col == 7 ? 0xFFFFFF : 0));
}
// makes the picture of the whole movie at time t (ms) into dst: clips, crossfade, filters, fades, titles
static void render(int t, unsigned* dst) {
    int a0 = -1, a1 = -1;
    for (int i = 0; i < P.nc; i++) if (t >= cs[i] && t < ce[i]) { if (a0 < 0) a0 = i; else if (a1 < 0) a1 = i; }
    if (a0 < 0) black(dst);
    else {
        clip_image(a0, t, dst);
        if (a1 >= 0) {                                      // two clips overlap: crossfade
            clip_image(a1, t, g_b);
            int p = cxf[a1] > 0 ? (t - cs[a1]) * 256 / cxf[a1] : 256;
            for (int k = 0; k < pw * ph_; k++) dst[k] = mixpx(dst[k], g_b[k], p);
        }
    }
    for (int j = 0; j < P.nt; j++) if (t >= P.t[j].start && t < P.t[j].start + P.t[j].dur) draw_title(dst, P.t[j]);
}
// export shortcut: if the picture at time t is just an untouched picture of one clip, copies its compressed bytes into g_jb (no decoding,
// no quality loss). Returns the byte count, or 0 when the picture must be rendered and encoded.
static int pass_len(int t) {
    int a = -1;
    for (int i = 0; i < P.nc; i++) if (t >= cs[i] && t < ce[i]) { if (a >= 0) return 0; a = i; }
    if (a < 0) return 0;
    Clip& c = P.c[a]; MFile& f = mf[c.m];
    int lt = t - cs[a];
    if (c.filt || ramp(a, lt, false) < 256 || f.w != pw || f.h != ph_) return 0;
    for (int j = 0; j < P.nt; j++) if (t >= P.t[j].start && t < P.t[j].start + P.t[j].dur) return 0;
    unsigned fr = (unsigned)((c.in + lt * c.speed / 100) * f.fps / 1000);
    if (fr >= f.frames) fr = f.frames - 1;
    unsigned char ix[8];
    if (fat_read(&f.vc, f.cl, f.size, f.idx_off + fr * 4, ix, 8) != 8) return 0;
    unsigned x = u32(ix), y = u32(ix + 4);
    if (y <= x || y - x > CB_MAX || y > f.size) return 0;
    if (fat_read(&f.vc, f.cl, f.size, x, g_jb, y - x) != (int)(y - x)) return 0;
    return (int)(y - x);
}

// ------------------------------------------------------------------ sound mixing (22050 Hz, 16-bit stereo)
// adds the sound of one source (a video clip when isv, else an audio clip) into acc[] for output samples s0 .. s0+n-1
static void mix_one(int* acc, int s0, int n, int m, int start_ms, int dur_ms, int in_ms, int speed, int idx, bool isv, int vol) {
    MFile& f = mf[m];
    if (!f.alen || !f.rate) return;
    int a = start_ms * 441 / 20, b = (start_ms + dur_ms) * 441 / 20;       // 22050 samples per second = 441/20 per ms
    int lo = imax(s0, a), hi = imin(s0 + n, b);
    if (hi <= lo) return;
    int cnt = hi - lo, off = lo - a;
    unsigned x = (unsigned)(off * speed / 100);                            // how far into the source we are, in 22050 Hz samples
    unsigned sp = (x / AR) * f.rate + (x % AR) * f.rate / AR + (unsigned)(in_ms / 1000) * f.rate + (unsigned)(in_ms % 1000) * f.rate / 1000;
    unsigned step = ((unsigned)speed * f.rate / 100) * 4096 / AR;           // source samples per output sample (x 4096)
    unsigned bps = (unsigned)f.chans * 2, ns = f.alen / bps;
    if (sp >= ns) return;
    unsigned need = (((unsigned)(cnt - 1) * step) >> 12) + 2;
    unsigned k = need < ns - sp ? need : ns - sp;
    if (k * bps > 8192) k = 8192 / bps;
    short* sb = (short*)g_aux;
    if (fat_read(&f.ac, f.cl, f.size, f.aoff + sp * bps, g_aux, k * bps) != (int)(k * bps)) return;
    int gq = 256;
    for (int j = 0; j < cnt; j++) {
        if ((j & 15) == 0) {                                                 // the volume is recalculated every 16 samples
            int lt = (off + j) * 20 / 441;
            gq = isv ? ramp(idx, lt, true) * vol / 100 : vol * 256 / 100;
        }
        unsigned si = ((unsigned)j * step) >> 12;
        if (si >= k) break;
        int l = sb[si * f.chans], r = sb[si * f.chans + f.chans - 1];
        acc[(lo - s0 + j) * 2] += l * gq >> 8; acc[(lo - s0 + j) * 2 + 1] += r * gq >> 8;
    }
}
// mixes n (<= 512) output samples starting at sample s0 of the movie into out (stereo 16-bit)
static void mix_chunk(int s0, int n, short* out) {
    int* acc = (int*)(g_aux + 8192);
    for (int i = 0; i < n * 2; i++) acc[i] = 0;
    for (int i = 0; i < P.nc; i++) mix_one(acc, s0, n, P.c[i].m, cs[i], cd[i], P.c[i].in, P.c[i].speed, i, true, P.c[i].vol);
    for (int j = 0; j < P.na; j++) { ACl& a = P.a[j]; mix_one(acc, s0, n, a.m, a.start, a.len, a.in, 100, j, false, a.vol); }
    for (int i = 0; i < n * 2; i++) out[i] = (short)iclamp(acc[i], -32768, 32767);
}
// callback for the sound card: makes n bytes of the movie's sound starting at byte offset off
static void feed(unsigned off, unsigned char* dst, unsigned n) {
    int s = (int)(off / 4), cnt = (int)(n / 4); short* o = (short*)dst;
    while (cnt > 0) { int k = imin(cnt, 512); mix_chunk(s, k, o); o += k * 2; s += k; cnt -= k; }
}
#ifdef UAPP_BUILD
static unsigned feed_total = 0;
// hands sound to the kernel until it holds everything up to byte offset "upto" (the sound card pulls from there)
static void feed_fill(unsigned upto) {
    static unsigned char fb[8192];
    for (int guard = 0; guard < 64; guard++) {
        unsigned e = u_feed_end();
        if (e >= upto || e >= feed_total) return;
        unsigned n = feed_total - e; if (n > sizeof(fb)) n = sizeof(fb); n &= ~3u;
        if (!n) return;
        feed(e, fb, n);
        if (u_feed_push(fb, n) < 0) return;
    }
}
#endif
// does the project have any sound at all?
static bool has_sound() {
    for (int i = 0; i < P.nc; i++) if (mf[P.c[i].m].alen && P.c[i].vol) return true;
    return P.na > 0;
}

// ------------------------------------------------------------------ JPEG encoder (baseline, 4:2:0, standard Huffman tables)
static const unsigned char J_ZZ[64] = { 0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };
static const unsigned char J_Q[64] = { 16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29, 51, 87, 80, 62,
    18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92, 49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99 };
static const short J_C[64] = { 1448,1448,1448,1448,1448,1448,1448,1448, 2009,1703,1138,400,-400,-1138,-1703,-2009, 1892,784,-784,-1892,-1892,-784,784,1892, 1703,-400,-2009,-1138,1138,2009,400,-1703,
    1448,-1448,-1448,1448,1448,-1448,-1448,1448, 1138,-2009,400,1703,-1703,-400,2009,-1138, 784,-1892,1892,-784,-784,1892,-1892,784, 400,-1138,1703,-2009,2009,-1703,1138,-400 };
static const unsigned char J_DCB[16] = { 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 };
static const unsigned char J_DCV[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
static const unsigned char J_ACB[16] = { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 125 };
static const unsigned char J_ACV[162] = { 1,2,3,0,4,17,5,18,33,49,65,6,19,81,97,7,34,113,20,50,129,145,161,8,35,66,177,193,21,82,209,240,36,51,98,114,130,9,10,22,23,24,25,26,
    37,38,39,40,41,42,52,53,54,55,56,57,58,67,68,69,70,71,72,73,74,83,84,85,86,87,88,89,90,99,100,101,102,103,104,105,106,115,116,117,118,119,120,121,122,
    131,132,133,134,135,136,137,138,146,147,148,149,150,151,152,153,154,162,163,164,165,166,167,168,169,170,178,179,180,181,182,183,184,185,186,194,195,196,197,198,199,200,201,202,
    210,211,212,213,214,215,216,217,218,225,226,227,228,229,230,231,232,233,234,241,242,243,244,245,246,247,248,249,250 };
static unsigned char jq[64];                            // quantisation table for the chosen quality (natural order)
static unsigned short jdc_c[16], jac_c[256]; static unsigned char jdc_s[16], jac_s[256];    // Huffman codes and their lengths
static bool jtab_ok = false;
static unsigned char* jo; static int jn, jmax; static unsigned jbits; static int jbc;
static int jpred[3];
static int jblk[6][64];                                 // the 6 blocks of one 16x16 area: 4 brightness, 1 blue, 1 red
// builds the Huffman code table from the "number of codes per length" list and the symbol list
static void jbuild(const unsigned char* bits, const unsigned char* vals, unsigned short* code, unsigned char* size) {
    unsigned c = 0; int k = 0;
    for (int l = 1; l <= 16; l++) { for (int i = 0; i < bits[l - 1]; i++) { code[vals[k]] = (unsigned short)c; size[vals[k]] = (unsigned char)l; c++; k++; } c <<= 1; }
}
// writes one byte of the compressed picture (or just counts it when the buffer is full)
static void jbyte(int b) { if (jn < jmax) jo[jn] = (unsigned char)b; jn++; }
static void jw16(int v) { jbyte(v >> 8); jbyte(v & 255); }
// writes "len" bits; a 0xFF byte must be followed by 0x00 in JPEG data
static void jput(unsigned code, int len) {
    jbits = (jbits << len) | (code & ((1u << len) - 1)); jbc += len;
    while (jbc >= 8) { int b = (jbits >> (jbc - 8)) & 255; jbyte(b); if (b == 255) jbyte(0); jbc -= 8; }
}
// number of bits needed for a positive number
static int jnb(int v) { int n = 0; while (v) { n++; v >>= 1; } return n; }
// transforms an 8x8 block (picture -> frequencies), divides by the quantisation table and Huffman-codes it
static void jblock(const int* in, int comp) {
    int t[64], o[64], q[64];
    for (int y = 0; y < 8; y++) for (int u = 0; u < 8; u++) { int s = 0; for (int x = 0; x < 8; x++) s += J_C[u * 8 + x] * in[y * 8 + x]; t[y * 8 + u] = s >> 6; }
    for (int x = 0; x < 8; x++) for (int v = 0; v < 8; v++) { int s = 0; for (int y = 0; y < 8; y++) s += J_C[v * 8 + y] * t[y * 8 + x]; o[v * 8 + x] = (s + (1 << 17)) >> 18; }
    for (int k = 0; k < 64; k++) { int v = o[J_ZZ[k]], d = jq[J_ZZ[k]]; q[k] = v >= 0 ? (v + d / 2) / d : -((-v + d / 2) / d); }
    int dc = q[0] - jpred[comp]; jpred[comp] = q[0];
    int ad = dc < 0 ? -dc : dc, cat = jnb(ad);
    jput(jdc_c[cat], jdc_s[cat]); if (cat) jput((unsigned)(dc < 0 ? dc - 1 : dc), cat);
    int run = 0;
    for (int k = 1; k < 64; k++) {
        int v = q[k];
        if (!v) { run++; continue; }
        while (run > 15) { jput(jac_c[0xF0], jac_s[0xF0]); run -= 16; }
        int av = v < 0 ? -v : v, c2 = jnb(av), sym = (run << 4) | c2;
        jput(jac_c[sym], jac_s[sym]); jput((unsigned)(v < 0 ? v - 1 : v), c2);
        run = 0;
    }
    if (run) jput(jac_c[0], jac_s[0]);                      // end of block
}
// compresses a picture (0x00RRGGBB, w x h) into out; returns the number of bytes, or 0 if it did not fit in maxlen
static int jpeg_enc(const unsigned* px, int w, int h, int quality, unsigned char* out, int maxlen) {
    if (!jtab_ok) { jbuild(J_DCB, J_DCV, jdc_c, jdc_s); jbuild(J_ACB, J_ACV, jac_c, jac_s); jtab_ok = true; }
    int sc = quality < 50 ? 5000 / quality : 200 - quality * 2;
    for (int i = 0; i < 64; i++) jq[i] = (unsigned char)iclamp((J_Q[i] * sc + 50) / 100, 1, 255);
    jo = out; jn = 0; jmax = maxlen; jbits = 0; jbc = 0; jpred[0] = jpred[1] = jpred[2] = 0;
    jw16(0xFFD8);
    jw16(0xFFDB); jw16(67); jbyte(0); for (int k = 0; k < 64; k++) jbyte(jq[J_ZZ[k]]);
    jw16(0xFFC0); jw16(17); jbyte(8); jw16(h); jw16(w); jbyte(3); jbyte(1); jbyte(0x22); jbyte(0); jbyte(2); jbyte(0x11); jbyte(0); jbyte(3); jbyte(0x11); jbyte(0);
    jw16(0xFFC4); jw16(2 + 17 + 12); jbyte(0x00); for (int i = 0; i < 16; i++) jbyte(J_DCB[i]); for (int i = 0; i < 12; i++) jbyte(J_DCV[i]);
    jw16(0xFFC4); jw16(2 + 17 + 162); jbyte(0x10); for (int i = 0; i < 16; i++) jbyte(J_ACB[i]); for (int i = 0; i < 162; i++) jbyte(J_ACV[i]);
    jw16(0xFFDA); jw16(12); jbyte(3); jbyte(1); jbyte(0); jbyte(2); jbyte(0); jbyte(3); jbyte(0); jbyte(0); jbyte(63); jbyte(0);
    for (int my = 0; my < (h + 15) / 16; my++) for (int mx = 0; mx < (w + 15) / 16; mx++) {
        for (int i = 0; i < 64; i++) jblk[4][i] = jblk[5][i] = 0;
        for (int yy = 0; yy < 16; yy++) for (int xx = 0; xx < 16; xx++) {
            unsigned p = px[imin(my * 16 + yy, h - 1) * w + imin(mx * 16 + xx, w - 1)];
            int r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
            jblk[(yy >> 3) * 2 + (xx >> 3)][(yy & 7) * 8 + (xx & 7)] = ((19595 * r + 38470 * g + 7471 * b) >> 16) - 128;
            jblk[4][(yy >> 1) * 8 + (xx >> 1)] += (-11059 * r - 21709 * g + 32768 * b) >> 16;     // blue difference (4 pixels added up)
            jblk[5][(yy >> 1) * 8 + (xx >> 1)] += (32768 * r - 27439 * g - 5329 * b) >> 16;       // red difference
        }
        for (int i = 0; i < 64; i++) { jblk[4][i] /= 4; jblk[5][i] /= 4; }
        jblock(jblk[0], 0); jblock(jblk[1], 0); jblock(jblk[2], 0); jblock(jblk[3], 0); jblock(jblk[4], 1); jblock(jblk[5], 2);
    }
    if (jbc) jput(0x7F, 8 - jbc);                           // pad the last byte with 1 bits
    jw16(0xFFD9);
    return jn > jmax ? 0 : jn;
}

#pragma GCC pop_options          // back to small code
// ------------------------------------------------------------------ editing (every edit first stops playback and saves an undo step)
static void stop_play() { if (g_feeding) { audio_stop(); g_feeding = false; } g_play = false; }
// remembers the project so Undo can come back to it
static void push_undo() {
    if (!ust) return;
    if (un == MAXU) { for (int i = 1; i < MAXU; i++) ust[i - 1] = ust[i]; un--; }
    ust[un++] = P; rn = 0;
}
// call before changing the project
static void edit_begin() { stop_play(); push_undo(); }
// makes the selection point at something that exists
static void fix_sel() {
    if (sel_k == 1 && sel_i >= P.nc) sel_k = 0;
    if (sel_k == 2 && sel_i >= P.nt) sel_k = 0;
    if (sel_k == 3 && sel_i >= P.na) sel_k = 0;
    if (!sel_k) sel_i = 0;
}
static void do_undo() { if (!un) return; stop_play(); rst[rn++] = P; P = ust[--un]; fix_sel(); relayout(); msg("Undo"); }
static void do_redo() { if (!rn) return; stop_play(); ust[un++] = P; P = rst[--rn]; fix_sel(); relayout(); msg("Redo"); }
// puts the playhead at ms (snapped to a picture) and scrolls the timeline if it is out of view
static void set_ph(int ms) {
    ph = snap_ms(iclamp(ms, 0, imax(0, total)));
    int pps = pps_tab[zoom], vis = TLW * 1000 / pps;
    if (ph < scr) scr = imax(0, ph - vis / 8);
    if (ph > scr + vis - 20 * 1000 / pps) scr = ph - vis / 2;
}
// starts a new empty project
static void do_new() { edit_begin(); P.nc = P.nt = P.na = 0; sel_k = 0; ph = 0; scr = 0; nmf = 0; relayout(); msg("New project"); }
// adds a video file from the bin at the end of the video track
static void add_clip(const Bin& b) {
    int m = mf_get(b.name, b.cl, b.size, 0);
    if (m < 0) { msg("Not a valid .xvd video"); return; }
    if (P.nc >= MAXC) { msg("Too many clips"); return; }
    edit_begin();
    if (P.nc == 0) { pw = mf[m].w; ph_ = mf[m].h; pfps = mf[m].fps; }
    Clip c = { m, 0, mf_ms(m), 100, 0, 0, 0, 100, 0 };
    P.c[P.nc++] = c; relayout();
    sel_k = 1; sel_i = P.nc - 1; set_ph(cs[sel_i]);
    msg("Clip added");
}
// adds a .wav from the bin to the audio track at the playhead
static void add_audio(const Bin& b) {
    int m = mf_get(b.name, b.cl, b.size, 1);
    if (m < 0) { msg("Not a valid 16-bit .wav"); return; }
    if (P.na >= MAXA) { msg("Too many audio clips"); return; }
    edit_begin();
    ACl a = { m, ph, 0, mf_ms(m), 100 };
    P.a[P.na++] = a; sel_k = 3; sel_i = P.na - 1; relayout();
    msg("Audio added at the playhead");
}
// adds a text overlay at the playhead
static void add_title() {
    if (P.nt >= MAXT) { msg("Too many titles"); return; }
    edit_begin();
    Title t; t.start = ph; t.dur = 3000; t.scale = 3; t.col = 0; t.pos = 7; scpy(t.text, "Title", 32);
    P.t[P.nt++] = t; sel_k = 2; sel_i = P.nt - 1; g_focus = 2; relayout();
    msg("Title added: type its text");
}
// removes the selected clip (the video track closes the gap: ripple delete)
static void do_delete() {
    if (!sel_k) { msg("Select something first"); return; }
    edit_begin();
    if (sel_k == 1) { for (int i = sel_i + 1; i < P.nc; i++) P.c[i - 1] = P.c[i]; P.nc--; }
    else if (sel_k == 2) { for (int i = sel_i + 1; i < P.nt; i++) P.t[i - 1] = P.t[i]; P.nt--; }
    else { for (int i = sel_i + 1; i < P.na; i++) P.a[i - 1] = P.a[i]; P.na--; }
    sel_k = 0; relayout(); set_ph(ph); msg("Deleted");
}
// copies the selected item (video clips: right after the original)
static void do_dup() {
    if (sel_k == 1 && P.nc < MAXC) { edit_begin(); for (int i = P.nc; i > sel_i + 1; i--) P.c[i] = P.c[i - 1]; P.c[sel_i + 1] = P.c[sel_i]; P.c[sel_i + 1].xf = 0; P.nc++; sel_i++; }
    else if (sel_k == 2 && P.nt < MAXT) { edit_begin(); P.t[P.nt] = P.t[sel_i]; P.t[P.nt].start += P.t[sel_i].dur; P.nt++; sel_i = P.nt - 1; }
    else if (sel_k == 3 && P.na < MAXA) { edit_begin(); P.a[P.na] = P.a[sel_i]; P.a[P.na].start += P.a[sel_i].len; P.na++; sel_i = P.na - 1; }
    else { msg(sel_k ? "No room for a copy" : "Select something first"); return; }
    relayout(); msg("Duplicated");
}
// cuts the selected item (or the clip under the playhead) in two at the playhead
static void do_split() {
    int k = sel_k, i = sel_i;
    if (!k) { k = 1; i = -1; for (int j = 0; j < P.nc; j++) if (ph >= cs[j] && ph < ce[j]) i = j; if (i < 0) { msg("Put the playhead on a clip"); return; } }
    if (k == 1) {
        int lt = ph - cs[i];
        if (lt < 100 || lt > cd[i] - 100 || P.nc >= MAXC) { msg("Move the playhead inside the clip"); return; }
        edit_begin();
        for (int j = P.nc; j > i + 1; j--) P.c[j] = P.c[j - 1];
        int sd = lt * P.c[i].speed / 100;
        P.c[i + 1] = P.c[i]; P.c[i + 1].in += sd; P.c[i + 1].len -= sd; P.c[i + 1].xf = 0; P.c[i + 1].fin = 0;
        P.c[i].len = sd; P.c[i].fout = 0; P.nc++; sel_k = 1; sel_i = i + 1;
    } else if (k == 2) {
        Title& t = P.t[i]; int lt = ph - t.start;
        if (lt < 100 || lt > t.dur - 100 || P.nt >= MAXT) { msg("Move the playhead inside the title"); return; }
        edit_begin(); P.t[P.nt] = P.t[i]; P.t[P.nt].start = ph; P.t[P.nt].dur = P.t[i].dur - lt; P.t[i].dur = lt; P.nt++;
    } else {
        ACl& a = P.a[i]; int lt = ph - a.start;
        if (lt < 100 || lt > a.len - 100 || P.na >= MAXA) { msg("Move the playhead inside the audio clip"); return; }
        edit_begin(); P.a[P.na] = P.a[i]; P.a[P.na].start = ph; P.a[P.na].in += lt; P.a[P.na].len -= lt; P.a[i].len = lt; P.na++;
    }
    relayout(); msg("Split");
}
// removes everything before (left = true) or after the playhead from the selected item
static void do_trim(bool left) {
    if (sel_k == 1) {
        int i = sel_i, lt = ph - cs[i];
        if (lt < 100 || lt > cd[i] - 100) { msg("Move the playhead inside the clip"); return; }
        edit_begin(); Clip& c = P.c[i]; int sd = lt * c.speed / 100;
        if (left) { c.in += sd; c.len -= sd; c.fin = 0; } else { c.len = sd; c.fout = 0; }
    } else if (sel_k == 2) {
        Title& t = P.t[sel_i]; int lt = ph - t.start;
        if (lt < 100 || lt > t.dur - 100) { msg("Move the playhead inside the title"); return; }
        edit_begin(); if (left) { t.start = ph; t.dur -= lt; } else t.dur = lt;
    } else if (sel_k == 3) {
        ACl& a = P.a[sel_i]; int lt = ph - a.start;
        if (lt < 100 || lt > a.len - 100) { msg("Move the playhead inside the audio clip"); return; }
        edit_begin(); if (left) { a.start = ph; a.in += lt; a.len -= lt; } else a.len = lt;
    } else { msg("Select something first"); return; }
    relayout(); msg(left ? "Start trimmed" : "End trimmed");
}

// ------------------------------------------------------------------ the inspector (properties of the selection)
static const char* const FILTN[7] = { "None", "Bright+", "Bright-", "Grey", "Invert", "Sepia", "Blur" };
static const int SPEEDS[3] = { 50, 100, 200 };
// number of property rows (not counting the header line) for the selection
static int insp_rows() { return sel_k == 1 ? 6 : (sel_k == 2 ? 5 : (sel_k == 3 ? 2 : 0)); }
// text of row r (1..): the label and its value
static void insp_row(int r, const char** label, char* val, bool* swatch) {
    *swatch = false; val[0] = 0; char* o = val;
    if (sel_k == 1) {
        Clip& c = P.c[sel_i];
        switch (r) {
            case 1: *label = "Speed"; o = put_str(o, c.speed == 50 ? "0.5x" : (c.speed == 100 ? "1x" : "2x")); break;
            case 2: *label = "Fade in"; o = put_int(o, c.fin / 100); o = put_str(o, "/10 s"); break;
            case 3: *label = "Fade out"; o = put_int(o, c.fout / 100); o = put_str(o, "/10 s"); break;
            case 4: *label = "Crossfade"; o = put_int(o, c.xf / 100); o = put_str(o, "/10 s"); break;
            case 5: *label = "Volume"; o = put_int(o, c.vol); o = put_str(o, "%"); break;
            default: *label = "Filter"; o = put_str(o, FILTN[c.filt]); break;
        }
    } else if (sel_k == 2) {
        Title& t = P.t[sel_i];
        switch (r) {
            case 1: *label = "Size"; o = put_int(o, t.scale); o = put_str(o, "x"); break;
            case 2: *label = "Colour"; *swatch = true; break;
            case 3: *label = "Position"; o = put_str(o, POSN[t.pos]); break;
            case 4: *label = "Start"; fmt_time(o, t.start); return;
            default: *label = "Length"; fmt_time(o, t.dur); return;
        }
    } else {
        ACl& a = P.a[sel_i];
        if (r == 1) { *label = "Volume"; o = put_int(o, a.vol); o = put_str(o, "%"); } else { *label = "Start"; fmt_time(o, a.start); return; }
    }
    *o = 0;
}
// changes the value of row r one step down (dir = -1) or up (dir = +1)
static void insp_adj(int r, int dir) {
    edit_begin();
    if (sel_k == 1) {
        Clip& c = P.c[sel_i];
        switch (r) {
            case 1: { int k = 1; for (int i = 0; i < 3; i++) if (SPEEDS[i] == c.speed) k = i; k = iclamp(k + dir, 0, 2); c.speed = SPEEDS[k]; break; }
            case 2: c.fin = iclamp(c.fin + dir * 100, 0, 5000); break;
            case 3: c.fout = iclamp(c.fout + dir * 100, 0, 5000); break;
            case 4: c.xf = sel_i ? iclamp(c.xf + dir * 100, 0, 3000) : 0; break;
            case 5: c.vol = iclamp(c.vol + dir * 25, 0, 200); break;
            default: c.filt = iclamp(c.filt + dir, 0, 6); break;
        }
    } else if (sel_k == 2) {
        Title& t = P.t[sel_i];
        switch (r) {
            case 1: t.scale = iclamp(t.scale + dir, 1, 4); break;
            case 2: t.col = (t.col + dir + 8) & 7; break;
            case 3: t.pos = (t.pos + dir + 9) % 9; break;
            case 4: t.start = imax(0, t.start + dir * 250); break;
            default: t.dur = imax(250, t.dur + dir * 250); break;
        }
    } else {
        ACl& a = P.a[sel_i];
        if (r == 1) a.vol = iclamp(a.vol + dir * 25, 0, 300); else a.start = imax(0, a.start + dir * 250);
    }
    relayout();
}

// ------------------------------------------------------------------ the bin (files on the drive)
// reads the file list of the current tab: 0 = /Videos/*.xvd, 1 = /Music/*.wav, 2 = /Documents/*.xvp (projects)
static void bin_refresh() {
    nbin = 0; bin_sc = 0; bin_sel = -1;
    FatEntry d;
    if (!bin || !fat_ok() || !fat_resolve(bin_tab == 0 ? "/Videos" : (bin_tab == 1 ? "/Music" : "/Documents"), &d) || !(d.attr & FAT_DIR)) return;
    FatEntry* e = (FatEntry*)kmalloc(sizeof(FatEntry) * 64);
    if (!e) return;
    int n = fat_list(d.cluster, e, 64);
    const char* ext = bin_tab == 0 ? ".xvd" : (bin_tab == 1 ? ".wav" : ".xvp");
    for (int i = 0; i < n && nbin < MAXBIN; i++) {
        if ((e[i].attr & FAT_DIR) || !ends_ci(e[i].name, ext)) continue;
        scpy(bin[nbin].name, e[i].name, 64); bin[nbin].cl = e[i].cluster; bin[nbin].size = e[i].size; nbin++;
    }
    kfree(e);
}

// ------------------------------------------------------------------ saving and loading projects (.xvp text files in /Documents)
// writes the project as text:  header line, then one line per clip (file name last, because it may contain spaces)
static void save_project() {
    stop_play();
    if (!g_name[0] || !fat_ok()) { msg("Type a project name first"); return; }
    char* o = (char*)g_src;
    o = put_str(o, "XVP1 "); o = put_int(o, pw); *o++ = ' '; o = put_int(o, ph_); *o++ = ' '; o = put_int(o, pfps); *o++ = '\n';
    for (int i = 0; i < P.nc; i++) { Clip& c = P.c[i]; o = put_str(o, "V");
        const int v[9] = { 0, c.in, c.len, c.speed, c.fin, c.fout, c.xf, c.vol, c.filt };
        for (int k = 1; k < 9; k++) { *o++ = ' '; o = put_int(o, v[k]); }
        *o++ = ' '; o = put_str(o, mf[c.m].name); *o++ = '\n'; }
    for (int i = 0; i < P.nt; i++) { Title& t = P.t[i]; o = put_str(o, "T");
        const int v[5] = { t.start, t.dur, t.scale, t.col, t.pos };
        for (int k = 0; k < 5; k++) { *o++ = ' '; o = put_int(o, v[k]); }
        *o++ = ' '; o = put_str(o, t.text); *o++ = '\n'; }
    for (int i = 0; i < P.na; i++) { ACl& a = P.a[i]; o = put_str(o, "A");
        const int v[4] = { a.start, a.in, a.len, a.vol };
        for (int k = 0; k < 4; k++) { *o++ = ' '; o = put_int(o, v[k]); }
        *o++ = ' '; o = put_str(o, mf[a.m].name); *o++ = '\n'; }
    char path[64]; char* q = put_str(path, "/Documents/"); q = put_str(q, g_name); put_str(q, ".xvp");
    FatEntry d; unsigned dummy;
    if (!fat_resolve("/Documents", &d)) fat_mkdir(fat_root(), "Documents", &dummy);
    fat_stamp_now();
    if (fat_write_file(path, g_src, (unsigned)((char*)o - (char*)g_src))) msg("Project saved to /Documents"); else msg("Could not save the project");
}
// reads a project file (from the bin) and replaces the current project with it
static void load_project(const Bin& b) {
    stop_play();
    unsigned n = b.size < 60000 ? b.size : 60000; FatCursor c = { 0, 0, 0 };
    char* t = (char*)g_src;
    if (fat_read(&c, b.cl, b.size, 0, t, n) != (int)n) { msg("Could not read the project"); return; }
    t[n] = 0;
    if (t[0] != 'X' || t[1] != 'V' || t[2] != 'P') { msg("Not a project file"); return; }
    push_undo();
    P.nc = P.nt = P.na = 0; nmf = 0; sel_k = 0; int skipped = 0;
    const char* p = t; while (*p && *p != '\n') p++;
    { const char* h = t + 5; int w = rd_int(h), hh = rd_int(h), f = rd_int(h); if (w > 0) { pw = w; ph_ = hh; pfps = f; } }
    while (*p) {
        while (*p == '\n') p++;
        char kind = *p; if (!kind) break;
        const char* q = p + 1;
        if (kind == 'V' && P.nc < MAXC) {
            Clip cl; cl.in = rd_int(q); cl.len = rd_int(q); cl.speed = rd_int(q); cl.fin = rd_int(q); cl.fout = rd_int(q); cl.xf = rd_int(q); cl.vol = rd_int(q); cl.filt = rd_int(q);
            while (*q == ' ') q++;
            char nm[64]; int k = 0; while (*q && *q != '\n' && k < 63) nm[k++] = *q++; nm[k] = 0;
            char path[80]; put_str(put_str(path, "/Videos/"), nm); FatEntry e;
            cl.m = fat_resolve(path, &e) ? mf_get(nm, e.cluster, e.size, 0) : -1;
            if (cl.m >= 0 && (cl.speed == 50 || cl.speed == 100 || cl.speed == 200) && cl.len > 0) P.c[P.nc++] = cl; else skipped++;
        } else if (kind == 'T' && P.nt < MAXT) {
            Title ti; ti.start = rd_int(q); ti.dur = rd_int(q); ti.scale = iclamp(rd_int(q), 1, 4); ti.col = rd_int(q) & 7; ti.pos = iclamp(rd_int(q), 0, 8);
            while (*q == ' ') q++;
            int k = 0; while (*q && *q != '\n' && k < 31) ti.text[k++] = *q++; ti.text[k] = 0;
            P.t[P.nt++] = ti;
        } else if (kind == 'A' && P.na < MAXA) {
            ACl a; a.start = rd_int(q); a.in = rd_int(q); a.len = rd_int(q); a.vol = rd_int(q);
            while (*q == ' ') q++;
            char nm[64]; int k = 0; while (*q && *q != '\n' && k < 63) nm[k++] = *q++; nm[k] = 0;
            char path[80]; put_str(put_str(path, "/Music/"), nm); FatEntry e;
            a.m = fat_resolve(path, &e) ? mf_get(nm, e.cluster, e.size, 1) : -1;
            if (a.m >= 0 && a.len > 0) P.a[P.na++] = a; else skipped++;
        }
        while (*q && *q != '\n') q++;
        p = q;
    }
    relayout(); ph = 0; scr = 0; pv_fr = -1;
    { int k = 0; while (b.name[k] && b.name[k] != '.' && k < 27) { g_name[k] = b.name[k]; k++; } g_name[k] = 0; }
    msg(skipped ? "Project loaded (some files were missing)" : "Project loaded");
}

// ------------------------------------------------------------------ export
// stops the export; the half written file is deleted
static void exp_abort(const char* why) {
    fat_wclose(&X.w);
    FatEntry d, e;
    if (fat_resolve("/Videos", &d) && fat_find(d.cluster, X.name, &e)) fat_delete(&e);
    X.st = 0; msg(why);
}
// starts exporting the project to /Videos/<name>.xvd
static void exp_start() {
    if (X.st) return;
    if (!P.nc) { msg("Nothing to export: add a clip first"); return; }
    if (!g_name[0]) { msg("Type a name first"); return; }
    stop_play();
    char* o = put_str(X.name, g_name); put_str(o, ".xvd");
    for (int i = 0; i < nmf; i++) if (!mf[i].wav && same_ci(mf[i].name, X.name)) { msg("That name is used by a clip: pick another"); return; }
    X.n = (total * pfps + 999) / 1000;
    if (X.n < 1) X.n = 1;
    if (X.n > MAXFRAMES) { msg("Too long to export (limit 3000 pictures)"); return; }
    FatEntry d; unsigned cl;
    if (!fat_ok()) { msg("No data drive"); return; }
    if (fat_resolve("/Videos", &d)) cl = d.cluster; else if (!fat_mkdir(fat_root(), "Videos", &cl)) { msg("Cannot create /Videos"); return; }
    fat_stamp_now();
    if (!fat_wopen(cl, X.name, &X.w)) { msg("Cannot create the file"); return; }
    for (int i = 0; i < 512; i++) g_aux[i] = 0;
    if (!fat_wwrite(&X.w, g_aux, 512)) { exp_abort("Disk full"); return; }
    X.st = 1; X.k = 0; X.pos = 512; X.q = 75; X.atotal = (unsigned)X.n * AR / (unsigned)pfps; X.asamp = 0;
    msg("Exporting...");
}
// does a little more of the export (called from draw: stops after about 30 ms so the desktop stays responsive)
static void exp_step() {
    unsigned t0 = ticks;
    do {
        if (X.st == 1) {
            if (X.k < X.n) {
                int t = X.k * 1000 / pfps, len = pass_len(t);
                if (!len) {
                    render(t, g_p);
                    for (int q = X.q; ; q -= 15) { len = jpeg_enc(g_p, pw, ph_, q, g_jb, CB_MAX); if (len || q < 20) break; }
                    if (!len) { exp_abort("A picture is too big to store"); return; }
                }
                g_idx[X.k] = X.pos;
                if (!fat_wwrite(&X.w, g_jb, (unsigned)len)) { exp_abort("Disk full: export cancelled"); return; }
                X.pos += (unsigned)len; X.k++;
            } else {                                             // all pictures written: index, padding, then the sound
                g_idx[X.n] = X.pos; X.idxoff = X.pos;
                if (!fat_wwrite(&X.w, g_idx, (unsigned)(X.n + 1) * 4)) { exp_abort("Disk full: export cancelled"); return; }
                X.pos += (unsigned)(X.n + 1) * 4;
                unsigned pad = (512 - X.pos % 512) % 512;
                for (unsigned i = 0; i < 512; i++) g_aux[i] = 0;
                if (pad && !fat_wwrite(&X.w, g_aux, pad)) { exp_abort("Disk full: export cancelled"); return; }
                X.pos += pad; X.aoff = X.pos; X.st = 2;
            }
        } else if (X.st == 2) {
            if (X.asamp < X.atotal) {
                int c = (int)imin(512, (int)(X.atotal - X.asamp));
                mix_chunk((int)X.asamp, c, (short*)(g_aux + 16384));
                if (!fat_wwrite(&X.w, g_aux + 16384, (unsigned)c * 4)) { exp_abort("Disk full: export cancelled"); return; }
                X.asamp += (unsigned)c;
            } else {                                             // finished: close the file and write the real header
                if (!fat_wclose(&X.w)) { exp_abort("Could not finish the file"); return; }
                unsigned char* h = g_aux; for (int i = 0; i < 512; i++) h[i] = 0;
                h[0] = 'X'; h[1] = 'V'; h[2] = 'I'; h[3] = 'D'; h[4] = (unsigned char)pw; h[5] = (unsigned char)(pw >> 8); h[6] = (unsigned char)ph_; h[7] = (unsigned char)(ph_ >> 8);
                h[8] = (unsigned char)pfps; h[9] = 0;
                const unsigned v[6] = { (unsigned)X.n, X.aoff, X.atotal * 4, AR, 2, X.idxoff };
                for (int k = 0; k < 6; k++) for (int b = 0; b < 4; b++) h[12 + k * 4 + b] = (unsigned char)(v[k] >> (8 * b));
                fat_wpatch_first(&X.w, h);
                X.st = 0; pv_fr = -1;
                char* o = put_str(msg_t, "Exported /Videos/"); put_str(o, X.name); msg_tk = ticks;
                if (bin_tab == 0) bin_refresh();
                return;
            }
        } else return;
    } while (ticks - t0 < 3);
}

// ------------------------------------------------------------------ playback
// starts playing from the playhead (picture + sound)
static void start_play() {
    if (!P.nc) { msg("Add a clip first"); return; }
    if (X.st) return;
    if (audio_playing() && !g_feeding) { msg("Stop the Media Player first"); return; }
    if (ph >= total - 40) set_ph(0);
    g_play = true; play_base = ph; play_tk = ticks;
    if (g_feeding) { audio_stop(); g_feeding = false; }
    if (has_sound()) {
        unsigned tot = (unsigned)(total * 441 / 20) * 4, st = (unsigned)(ph * 441 / 20) * 4;
#ifdef UAPP_BUILD
        feed_total = tot; u_feed_reset(st); feed_fill(st + 131072);                 // the first 128 KB are ready before the card starts
        if (u_feed_begin(AR, 2, tot) == AUDIO_OK) g_feeding = true;
#else
        if (audio_play_feed(AR, 2, tot, st, feed) == AUDIO_OK) g_feeding = true;
#endif
    }
}
// moves the playhead to follow the sound (or the timer when there is no sound card)
static void play_update() {
    int t = (g_feeding && audio_playing()) ? (int)audio_millis() : play_base + (int)(ticks - play_tk) * 10;
    if (g_feeding && !audio_playing()) t = total;
    if (t >= total) { ph = snap_ms(imax(0, total - 1)); stop_play(); return; }
    set_ph(t);
}

// ------------------------------------------------------------------ drawing helpers
static void fillr(int x, int y, int w, int h, unsigned c) { gfx_fill(g_cx + x, g_cy + y, w, h, c); }
static void txt(int x, int y, const char* s, unsigned c) { gfx_text(g_cx + x, g_cy + y, s, c, -1); }
// text cut off at maxpx pixels wide
static void txt_clip(int x, int y, const char* s, int maxpx, unsigned c) { char b[48]; int n = 0; while (s[n] && n < 46 && (n + 1) * 8 <= maxpx) { b[n] = s[n]; n++; } b[n] = 0; txt(x, y, b, c); }
// a push button; st 1 = lit (active), 2 = greyed out
static void btn(int x, int y, int w, int h, const char* s, int st) {
    unsigned top = st == 1 ? 0x5CB2F8 : 0x3A5F92, bot = st == 1 ? 0x2A78C8 : 0x1E3C66;
    gfx_gradient_v(g_cx + x, g_cy + y, w, h, st == 2 ? 0x24344C : top, st == 2 ? 0x1A2638 : bot);
    gfx_rect(g_cx + x, g_cy + y, w, h, st == 2 ? 0x34465F : 0x7FA6D8);
    int tw = slen(s) * 8;
    txt(x + (w - tw) / 2, y + (h - 16) / 2, s, st == 2 ? 0x6C7F98 : 0xFFFFFF);
}
// a straight line (used for fade marks)
static void dline(int x0, int y0, int x1, int y1, unsigned c) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1, sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx - dy;
    for (int guard = 0; guard < 2000; guard++) {
        gfx_pixel(g_cx + x0, g_cy + y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 > -dy) { e -= dy; x0 += sx; }
        if (e2 < dx) { e += dx; y0 += sy; }
    }
}
static int ms2x(int ms) { return TLX + (ms - scr) * pps_tab[zoom] / 1000; }
static int x2ms(int x) { return scr + (x - TLX) * 1000 / pps_tab[zoom]; }

// makes (if needed) the small picture shown inside the block of video clip i
static void thumb_for(int i) {
    Clip& c = P.c[i]; int key = c.m * 1000003 + c.in + 1;
    if (thkey[i] == key) return;
    thkey[i] = key;
    unsigned* t = g_th + i * TW * TH;
    if (!decode_frame(mf[c.m], (unsigned)(c.in * mf[c.m].fps / 1000), g_b)) { for (int k = 0; k < TW * TH; k++) t[k] = 0x203050; return; }
    for (int y = 0; y < TH; y++) for (int x = 0; x < TW; x++) t[y * TW + x] = g_b[(y * ph_ / TH) * pw + x * pw / TW];
}
// the picture preview, the play controls, time display
static void draw_preview() {
    fillr(PV_X - 2, PV_Y - 2, PV_W + 4, PV_H + 4, 0x000000);
    if (!P.nc) { txt(PV_X + 100, PV_Y + 120, "Pick a video in the bin and press Add clip", C_DIM); return; }
    if (!X.st) {
        int fr = ph * pfps / 1000;
        if (fr != pv_fr || ver != pv_ver) { render(fr * 1000 / pfps, g_p); pv_fr = fr; pv_ver = ver; }
    }
    int dw = PV_W, dh = PV_W * ph_ / pw;
    if (dh > PV_H) { dh = PV_H; dw = PV_H * pw / ph_; }
    gfx_blit_scaled(g_cx + PV_X + (PV_W - dw) / 2, g_cy + PV_Y + (PV_H - dh) / 2, dw, dh, g_p, pw, ph_, pw);
}
// the properties panel on the right
static void draw_inspector() {
    fillr(INS_X, INS_Y, 204, 298, C_PANEL); gfx_rect(g_cx + INS_X, g_cy + INS_Y, 204, 298, C_EDGE);
    txt(INS_X + 8, INS_Y + 4, sel_k == 1 ? "Video clip" : (sel_k == 2 ? "Title" : (sel_k == 3 ? "Audio clip" : "Nothing selected")), C_ACC);
    if (!sel_k) { txt(INS_X + 8, INS_Y + 30, "Click a clip in the", C_DIM); txt(INS_X + 8, INS_Y + 48, "timeline to edit it.", C_DIM); txt(INS_X + 8, INS_Y + 80, "Drag a clip to move it,", C_DIM); txt(INS_X + 8, INS_Y + 98, "drag its edges to trim.", C_DIM); return; }
    int y0 = INS_Y + 24;
    if (sel_k == 2) {
        fillr(INS_X + 6, y0, 192, 20, g_focus == 2 ? 0x0A1830 : 0x07101F); gfx_rect(g_cx + INS_X + 6, g_cy + y0, 192, 20, g_focus == 2 ? C_ACC : C_EDGE);
        txt_clip(INS_X + 10, y0 + 2, P.t[sel_i].text, 184, 0xFFFFFF);
        if (g_focus == 2 && (ticks / 50) % 2) fillr(INS_X + 10 + slen(P.t[sel_i].text) * 8, y0 + 3, 2, 14, 0xFFFFFF);
    } else txt_clip(INS_X + 8, y0 + 2, sel_k == 1 ? mf[P.c[sel_i].m].name : mf[P.a[sel_i].m].name, 190, C_TXT);
    for (int r = 1; r <= insp_rows(); r++) {
        const char* lab; char val[24]; bool sw; insp_row(r, &lab, val, &sw);
        int y = y0 + r * 26;
        txt(INS_X + 6, y + 2, lab, C_DIM);
        btn(INS_X + 92, y, 20, 20, "-", 0); btn(INS_X + 180, y, 20, 20, "+", 0);
        if (sw) fillr(INS_X + 128, y + 2, 36, 16, TCOL[P.t[sel_i].col & 7]);
        else txt(INS_X + 114 + (64 - slen(val) * 8) / 2, y + 2, val, C_TXT);
    }
    if (sel_k == 1) { txt(INS_X + 8, y0 + 7 * 26 + 2, "Crossfade overlaps", 0x6C85A8); txt(INS_X + 8, y0 + 7 * 26 + 18, "with the previous clip.", 0x6C85A8); }
}
// ruler, tracks, clips, playhead and scrollbar
static void draw_timeline() {
    int pps = pps_tab[zoom];
    fillr(0, RUL_Y - 2, PW, PH - RUL_Y + 2, C_BG);
    txt(10, VT_Y + 24, "V", C_DIM); txt(10, TT_Y + 6, "T", C_DIM); txt(10, AT_Y + 12, "A", C_DIM);
    fillr(TLX, RUL_Y, TLW, 18, 0x14305A);
    fillr(TLX, VT_Y, TLW, VT_H, 0x0F2240); fillr(TLX, TT_Y, TLW, TT_H, 0x0F2240); fillr(TLX, AT_Y, TLW, AT_H, 0x0F2240);
    gfx_clip(g_cx + TLX, g_cy + RUL_Y, TLW, SB_Y - RUL_Y);
    static const int IV[7] = { 1, 2, 5, 10, 15, 30, 60 };
    int iv = 60; for (int i = 0; i < 7; i++) if (IV[i] * pps >= 70) { iv = IV[i]; break; }
    for (int s = (scr / 1000 / iv) * iv; ms2x(s * 1000) < TLX + TLW; s += iv) {
        int x = ms2x(s * 1000); if (x < TLX - 40) continue;
        fillr(x, RUL_Y + 8, 1, 10, C_DIM);
        char b[12]; char* o = put_int(b, s / 60); *o++ = ':'; *o++ = (char)('0' + (s % 60) / 10); *o++ = (char)('0' + s % 10); *o = 0;
        txt(x + 3, RUL_Y + 1, b, C_DIM);
        for (int k = 1; k < 5; k++) fillr(x + k * iv * pps / 5, RUL_Y + 14, 1, 4, 0x4A6585);
    }
    for (int i = 0; i < P.nc; i++) {
        int x0 = ms2x(cs[i]), x1 = ms2x(ce[i]);
        if (x1 < TLX || x0 > TLX + TLW) continue;
        int w = x1 - x0; if (w < 2) w = 2;
        bool dragged = (dmode == D_MOVE && sel_k == 1 && sel_i == i);
        gfx_gradient_v(g_cx + x0, g_cy + VT_Y, w, VT_H, 0x3B7BC2, 0x1B4378);
        thumb_for(i);
        if (w > TW + 6) gfx_blit_scaled(g_cx + x0 + 3, g_cy + VT_Y + 3, TW, TH, g_th + i * TW * TH, TW, TH, TW);
        txt_clip(x0 + 4, VT_Y + 49, mf[P.c[i].m].name, w - 6, 0xFFFFFF);
        if (w > TW + 30) { char b[16]; char* o = P.c[i].speed == 100 ? put_str(b, "") : put_str(b, P.c[i].speed == 50 ? "0.5x " : "2x "); if (P.c[i].filt) o = put_str(o, FILTN[P.c[i].filt]); *o = 0; txt(x0 + TW + 8, VT_Y + 6, b, 0xFFE9A0); }
        if (P.c[i].fin > 0) dline(x0, VT_Y + VT_H - 1, x0 + P.c[i].fin * pps / 1000 / 1, VT_Y + 1, 0xFFFFFF);
        if (P.c[i].fout > 0) dline(x1 - 1, VT_Y + VT_H - 1, x1 - 1 - P.c[i].fout * pps / 1000, VT_Y + 1, 0xFFFFFF);
        if (cxf[i] > 0) { int xw = cxf[i] * pps / 1000; gfx_blend(g_cx + x0, g_cy + VT_Y, xw, VT_H, 0xFFFFFF, 70); txt(x0 + xw / 2 - 4, VT_Y + 24, "X", 0xFFFFFF); }
        if (sel_k == 1 && sel_i == i) { gfx_rect(g_cx + x0, g_cy + VT_Y, w, VT_H, C_SEL); gfx_rect(g_cx + x0 + 1, g_cy + VT_Y + 1, w - 2, VT_H - 2, C_SEL); }
        else gfx_rect(g_cx + x0, g_cy + VT_Y, w, VT_H, 0x0A2040);
        if (dragged) gfx_blend(g_cx + x0, g_cy + VT_Y, w, VT_H, 0x000000, 120);
    }
    if (dmode == D_MOVE && sel_k == 1) {                                    // drop marker + the block under the pointer
        int bx = ms2x(ddrop < P.nc ? (ddrop == sel_i ? cs[sel_i] : cs[ddrop]) : total);
        fillr(bx - 1, VT_Y - 2, 3, VT_H + 4, 0xFF9040);
        int x0 = ms2x(cs[sel_i]) + ddx, w = imax(4, cd[sel_i] * pps / 1000);
        gfx_blend(g_cx + x0, g_cy + VT_Y, w, VT_H, 0xFFFFFF, 90); gfx_rect(g_cx + x0, g_cy + VT_Y, w, VT_H, 0xFFFFFF);
    }
    for (int j = 0; j < P.nt; j++) {
        int x0 = ms2x(P.t[j].start), x1 = ms2x(P.t[j].start + P.t[j].dur), w = imax(3, x1 - x0);
        gfx_gradient_v(g_cx + x0, g_cy + TT_Y, w, TT_H, 0xD9A23A, 0x8C5F14);
        txt_clip(x0 + 4, TT_Y + 6, P.t[j].text, w - 6, 0xFFFFFF);
        gfx_rect(g_cx + x0, g_cy + TT_Y, w, TT_H, sel_k == 2 && sel_i == j ? C_SEL : 0x4A3008);
    }
    for (int j = 0; j < P.na; j++) {
        int x0 = ms2x(P.a[j].start), x1 = ms2x(P.a[j].start + P.a[j].len), w = imax(3, x1 - x0);
        gfx_gradient_v(g_cx + x0, g_cy + AT_Y, w, AT_H, 0x3DBE86, 0x1B6B4A);
        for (int x = 2; x < w - 2; x += 3) { int hgt = 4 + ((x * 37 + j * 11) % 17); fillr(x0 + x, AT_Y + AT_H / 2 - hgt / 2, 1, hgt, 0x0F4A33); }
        txt_clip(x0 + 4, AT_Y + 2, mf[P.a[j].m].name, w - 6, 0xFFFFFF);
        gfx_rect(g_cx + x0, g_cy + AT_Y, w, AT_H, sel_k == 3 && sel_i == j ? C_SEL : 0x0F3A28);
    }
    int px = ms2x(ph);
    fillr(px, RUL_Y, 2, SB_Y - RUL_Y, 0xFF4040); fillr(px - 4, RUL_Y, 10, 5, 0xFF4040);
    gfx_noclip();
    int vis = TLW * 1000 / pps, tv = imax(total + vis / 2, vis);
    fillr(TLX, SB_Y, TLW, 10, 0x0A1730);
    int tx = TLX + scr * TLW / tv, tw = imax(24, vis * TLW / tv);
    gfx_gradient_v(g_cx + tx, g_cy + SB_Y, imin(tw, TLX + TLW - tx), 10, 0x5E8FC8, 0x2E5C94);
    txt(8, SB_Y + 24, "Space play  Left/Right frame  Up/Down clip edge  S split  Del delete  D copy  T title  U undo  Y redo", 0x6C85A8);
    txt(8, SB_Y + 42, "Drag clips to reorder, drag clip edges to trim, click the ruler to move the playhead. Delete removes the gap.", 0x6C85A8);
}
// draws the whole window
static void v_draw(GWin* w, int cx, int cy) {
    (void)w; g_cx = cx; g_cy = cy;
    fillr(0, 0, PW, PH, C_BG);
    if (!g_ok) { txt(20, 20, "Not enough memory for the Video Editor.", 0xFF8080); return; }
    if (g_play) play_update();
    if (X.st) exp_step();
    // top bar
    fillr(0, 0, PW, 28, C_PANEL);
    btn(4, 3, 40, 22, "New", 0); btn(48, 3, 44, 22, "Save", 0); btn(96, 3, 44, 22, "Undo", un ? 0 : 2); btn(144, 3, 44, 22, "Redo", rn ? 0 : 2);
    txt(198, 6, "Name", C_DIM);
    fillr(236, 4, 140, 20, g_focus == 1 ? 0x0A1830 : 0x07101F); gfx_rect(g_cx + 236, g_cy + 4, 140, 20, g_focus == 1 ? C_ACC : C_EDGE);
    txt_clip(240, 6, g_name, 132, 0xFFFFFF);
    if (g_focus == 1 && (ticks / 50) % 2) fillr(240 + slen(g_name) * 8, 7, 2, 14, 0xFFFFFF);
    btn(382, 3, 62, 22, "Export", X.st ? 2 : 0);
    if (X.st) {
        int pct = X.st == 1 ? X.k * 70 / X.n : 70 + (int)(X.asamp * 30 / (X.atotal ? X.atotal : 1));
        fillr(454, 8, 320, 12, 0x07101F); gfx_rect(g_cx + 454, g_cy + 8, 320, 12, C_EDGE);
        gfx_gradient_v(g_cx + 455, g_cy + 9, 318 * pct / 100, 10, 0x6CC0FF, 0x2A78C8);
        char b[12]; char* o = put_int(b, pct); put_str(o, "%"); txt(780, 6, b, C_TXT);
        btn(826, 3, 66, 22, "Cancel", 0);
    } else if (ticks - msg_tk < 600 && msg_t[0]) txt_clip(454, 6, msg_t, 440, 0xFFE9A0);
    // bin
    fillr(4, 32, 196, 292, C_PANEL); gfx_rect(g_cx + 4, g_cy + 32, 196, 292, C_EDGE);
    static const char* const TABN[3] = { "Videos", "Music", "Projects" };
    for (int i = 0; i < 3; i++) btn(6 + i * 64, 34, 62, 20, TABN[i], bin_tab == i ? 1 : 0);
    for (int r = 0; r < 12; r++) {
        int i = bin_sc + r; if (i >= nbin) break;
        int y = 58 + r * 20;
        if (i == bin_sel) fillr(6, y, 192, 20, 0x2A5A98);
        txt_clip(10, y + 2, bin[i].name, 184, C_TXT);
    }
    if (!nbin) txt(12, 62, bin_tab == 0 ? "No .xvd in /Videos" : (bin_tab == 1 ? "No .wav in /Music" : "No saved projects yet"), C_DIM);
    btn(6, 300, 34, 20, "Up", 0); btn(42, 300, 34, 20, "Dn", 0);
    btn(80, 300, 116, 20, bin_tab == 0 ? "Add clip" : (bin_tab == 1 ? "Add audio" : "Open"), bin_sel >= 0 ? 0 : 2);
    draw_preview();
    // transport row
    btn(206, 306, 32, 24, "|<", 0); btn(242, 306, 32, 24, "<", 0); btn(278, 306, 56, 24, g_play ? "Pause" : "Play", g_play ? 1 : 0); btn(338, 306, 32, 24, ">", 0); btn(374, 306, 32, 24, ">|", 0);
    { char b[40]; char* o = b; fmt_time(o, ph); o += slen(o); o = put_str(o, " / "); fmt_time(o, total); txt(414, 310, b, 0xFFFFFF); }
    { char b[24]; char* o = put_int(b, pw); *o++ = 'x'; o = put_int(o, ph_); *o++ = ' '; o = put_int(o, pfps); put_str(o, "fps"); txt(580, 310, b, C_DIM); }
    // edit row
    btn(206, 334, 52, 22, "Split", 0); btn(262, 334, 60, 22, "Trim L", 0); btn(326, 334, 60, 22, "Trim R", 0); btn(390, 334, 56, 22, "Delete", 0); btn(450, 334, 76, 22, "Duplicate", 0); btn(530, 334, 56, 22, "+Title", 0);
    txt(594, 337, "Zoom", C_DIM); btn(638, 334, 22, 22, "-", 0); btn(664, 334, 22, 22, "+", 0);
    draw_inspector();
    draw_timeline();
#ifdef UAPP_BUILD
    u_fast(g_play || X.st);                                         // the kernel's 50 ms timer asks for the next picture only while we play or export
    if (g_feeding && audio_playing()) feed_fill(u_feed_req() + 131072);
#endif
    if (g_play || X.st) { gwin_damage_rect(g_cx + PV_X, g_cy + PV_Y, PV_W, PV_H); gwin_damage_rect(g_cx + 200, g_cy + 306, 490, 22); gwin_damage_rect(g_cx + TLX, g_cy + RUL_Y, TLW, SB_Y - RUL_Y); if (X.st) gwin_damage_rect(g_cx + 440, g_cy, 460, 28); }
}

// ------------------------------------------------------------------ mouse and keyboard
// is the point inside the rectangle?
static bool inr(int x, int y, int rx, int ry, int rw, int rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }
// moves the playhead by a number of pictures
static void step_frames(int n) { stop_play(); set_ph(ph + n * 1000 / pfps + (n > 0 ? 1 : 0)); }
// jumps to the next (dir 1) or previous (dir -1) clip boundary
static void jump_edge(int dir) {
    stop_play();
    int best = dir > 0 ? total : 0;
    for (int i = 0; i <= P.nc; i++) { int e = i < P.nc ? cs[i] : total; if (dir > 0 ? (e > ph + 5 && e < best) : (e < ph - 5 && e > best)) best = e; }
    set_ph(best);
}
// the bin's action button
static void bin_action() {
    if (bin_sel < 0 || bin_sel >= nbin) return;
    if (bin_tab == 0) add_clip(bin[bin_sel]); else if (bin_tab == 1) add_audio(bin[bin_sel]); else load_project(bin[bin_sel]);
}
// mouse pressed
static bool v_click(GWin* w, int x, int y) {
    (void)w;
    if (!g_ok) return false;
    if (X.st) { if (inr(x, y, 826, 3, 66, 22)) exp_abort("Export cancelled"); return true; }
    g_focus = 0;                                            // clicking anywhere ends text typing, unless a text field is clicked below
    // top bar
    if (inr(x, y, 4, 3, 40, 22)) do_new();
    else if (inr(x, y, 48, 3, 44, 22)) save_project();
    else if (inr(x, y, 96, 3, 44, 22)) do_undo();
    else if (inr(x, y, 144, 3, 44, 22)) do_redo();
    else if (inr(x, y, 236, 4, 140, 20)) g_focus = 1;
    else if (inr(x, y, 382, 3, 62, 22)) exp_start();
    // bin
    else if (inr(x, y, 6, 34, 192, 20)) { int t = (x - 6) / 64; if (t > 2) t = 2; bin_tab = t; bin_refresh(); }
    else if (inr(x, y, 6, 58, 192, 240)) { int i = bin_sc + (y - 58) / 20; bin_sel = i < nbin ? i : -1; }
    else if (inr(x, y, 6, 300, 34, 20)) bin_sc = imax(0, bin_sc - 4);
    else if (inr(x, y, 42, 300, 34, 20)) { if (bin_sc + 12 < nbin) bin_sc += 4; }
    else if (inr(x, y, 80, 300, 116, 20)) bin_action();
    // transport
    else if (inr(x, y, 206, 306, 32, 24)) { stop_play(); set_ph(0); }
    else if (inr(x, y, 242, 306, 32, 24)) step_frames(-1);
    else if (inr(x, y, 278, 306, 56, 24)) { if (g_play) stop_play(); else start_play(); }
    else if (inr(x, y, 338, 306, 32, 24)) step_frames(1);
    else if (inr(x, y, 374, 306, 32, 24)) { stop_play(); set_ph(total); }
    // edit buttons
    else if (inr(x, y, 206, 334, 52, 22)) do_split();
    else if (inr(x, y, 262, 334, 60, 22)) do_trim(true);
    else if (inr(x, y, 326, 334, 60, 22)) do_trim(false);
    else if (inr(x, y, 390, 334, 56, 22)) do_delete();
    else if (inr(x, y, 450, 334, 76, 22)) do_dup();
    else if (inr(x, y, 530, 334, 56, 22)) add_title();
    else if (inr(x, y, 638, 334, 22, 22)) { int ms = x2ms(TLX + TLW / 2); zoom = imax(0, zoom - 1); scr = imax(0, ms - TLW * 500 / pps_tab[zoom]); }
    else if (inr(x, y, 664, 334, 22, 22)) { int ms = x2ms(TLX + TLW / 2); zoom = imin(4, zoom + 1); scr = imax(0, ms - TLW * 500 / pps_tab[zoom]); }
    // inspector
    else if (inr(x, y, INS_X, INS_Y, 204, 298)) {
        if (sel_k == 2 && inr(x, y, INS_X + 6, INS_Y + 24, 192, 20)) { edit_begin(); g_focus = 2; }
        else if (sel_k) {
            int r = (y - (INS_Y + 24)) / 26;
            if (r >= 1 && r <= insp_rows()) { if (inr(x, y, INS_X + 92, 0, 20, 600)) insp_adj(r, -1); else if (inr(x, y, INS_X + 180, 0, 20, 600)) insp_adj(r, 1); }
        }
    }
    // timeline
    else if (y >= RUL_Y - 2 && y < SB_Y + 12) {
        pv_fr = -1;
        if (y >= SB_Y) {                                                    // scrollbar
            int vis = TLW * 1000 / pps_tab[zoom], tv = imax(total + vis / 2, vis);
            dmode = D_SCROLL; scr = iclamp((x - TLX) * tv / TLW - vis / 2, 0, imax(0, tv - vis));
        } else if (x >= TLX && y < VT_Y - 2) { stop_play(); dmode = D_SCRUB; set_ph(x2ms(x)); }
        else if (x >= TLX) {
            int ms = x2ms(x); P0 = P; dx0 = x; ddx = 0; stop_play();
            if (y >= VT_Y && y < VT_Y + VT_H) {
                int hit = -1; for (int i = 0; i < P.nc; i++) if (ms >= cs[i] && ms < ce[i]) hit = i;      // (the later clip wins inside a crossfade)
                if (hit < 0) sel_k = 0;
                else {
                    sel_k = 1; sel_i = hit; dclip = P.c[hit];
                    int e0 = ms2x(cs[hit]), e1 = ms2x(ce[hit]);
                    dmode = (x < e0 + 6) ? D_TRIML : ((x > e1 - 7) ? D_TRIMR : D_MOVE); ddrop = hit;
                }
            } else if (y >= TT_Y && y < TT_Y + TT_H) {
                int hit = -1; for (int j = 0; j < P.nt; j++) if (ms >= P.t[j].start && ms < P.t[j].start + P.t[j].dur) hit = j;
                if (hit < 0) sel_k = 0;
                else { sel_k = 2; sel_i = hit; dtit = P.t[hit]; dmode = x < ms2x(P.t[hit].start) + 6 ? D_TL : (x > ms2x(P.t[hit].start + P.t[hit].dur) - 7 ? D_TR : D_TMOVE); }
            } else if (y >= AT_Y && y < AT_Y + AT_H) {
                int hit = -1; for (int j = 0; j < P.na; j++) if (ms >= P.a[j].start && ms < P.a[j].start + P.a[j].len) hit = j;
                if (hit < 0) sel_k = 0;
                else { sel_k = 3; sel_i = hit; daud = P.a[hit]; dmode = x < ms2x(P.a[hit].start) + 6 ? D_AL : (x > ms2x(P.a[hit].start + P.a[hit].len) - 7 ? D_AR : D_AMOVE); }
            } else sel_k = 0;
        }
    }
    return true;
}
// mouse moved (left_down = button held): carries out the current drag
static bool v_move(GWin* w, int x, int y, bool down) {
    (void)w; (void)y;
    if (!down || dmode == D_NONE) return false;
    int dms = (x - dx0) * 1000 / pps_tab[zoom];
    if (dmode == D_SCRUB) { set_ph(x2ms(x)); return true; }
    if (dmode == D_SCROLL) { int vis = TLW * 1000 / pps_tab[zoom], tv = imax(total + vis / 2, vis); scr = iclamp((x - TLX) * tv / TLW - vis / 2, 0, imax(0, tv - vis)); return true; }
    if (sel_k == 1 && sel_i < P.nc) {
        Clip& c = P.c[sel_i]; int med = mf_ms(c.m);
        if (dmode == D_MOVE) {
            ddx = x - dx0;
            int center = cs[sel_i] + cd[sel_i] / 2 + dms, idx = 0;      // the new place = number of other clips whose centre is left of ours
            for (int i = 0; i < P.nc; i++) if (i != sel_i && cs[i] + cd[i] / 2 < center) idx++;
            ddrop = idx >= sel_i ? idx + 1 : idx; if (ddrop > P.nc) ddrop = P.nc;
        } else if (dmode == D_TRIML) {
            int sd = iclamp(dms * dclip.speed / 100, -dclip.in, dclip.len - 200);
            c.in = dclip.in + sd; c.len = dclip.len - sd; relayout();
        } else if (dmode == D_TRIMR) {
            c.len = iclamp(dclip.len + dms * dclip.speed / 100, 200, imax(200, med - dclip.in)); relayout();
        }
    } else if (sel_k == 2 && sel_i < P.nt) {
        Title& t = P.t[sel_i];
        if (dmode == D_TMOVE) t.start = imax(0, dtit.start + dms);
        else if (dmode == D_TL) { int d = iclamp(dms, -dtit.start, dtit.dur - 250); t.start = dtit.start + d; t.dur = dtit.dur - d; }
        else if (dmode == D_TR) t.dur = imax(250, dtit.dur + dms);
        ver++;
    } else if (sel_k == 3 && sel_i < P.na) {
        ACl& a = P.a[sel_i]; int med = mf_ms(a.m);
        if (dmode == D_AMOVE) a.start = imax(0, daud.start + dms);
        else if (dmode == D_AL) { int d = iclamp(dms, -imin(daud.start, daud.in), daud.len - 200); a.start = daud.start + d; a.in = daud.in + d; a.len = daud.len - d; }
        else if (dmode == D_AR) a.len = iclamp(daud.len + dms, 200, imax(200, med - daud.in));
        ver++;
    }
    return true;
}
// mouse released: finish the drag (a clip move is applied here) and keep an undo step if something changed
static bool v_release(GWin* w, int x, int y) {
    (void)w; (void)x; (void)y;
    if (dmode == D_MOVE && sel_k == 1 && ddrop != sel_i && ddrop != sel_i + 1) {
        Clip c = P.c[sel_i]; int from = sel_i, to = ddrop > from ? ddrop - 1 : ddrop;
        if (to > from) for (int i = from; i < to; i++) P.c[i] = P.c[i + 1]; else for (int i = from; i > to; i--) P.c[i] = P.c[i - 1];
        P.c[to] = c; P.c[to].xf = 0; sel_i = to; relayout();
    }
    if (dmode != D_NONE && dmode != D_SCRUB && dmode != D_SCROLL) {
        bool changed = false; const char* a = (const char*)&P; const char* b = (const char*)&P0;
        for (unsigned i = 0; i < sizeof(P); i++) if (a[i] != b[i]) { changed = true; break; }
        if (changed && ust) { if (un == MAXU) { for (int i = 1; i < MAXU; i++) ust[i - 1] = ust[i]; un--; } ust[un++] = P0; rn = 0; }
    }
    dmode = D_NONE; ddx = 0;
    return true;
}
// a key was pressed
static bool v_key(GWin* w, int k) {
    (void)w;
    if (!g_ok) return false;
    if (X.st) { if (k == 27) exp_abort("Export cancelled"); return true; }
    if (g_focus) {
        char* s = g_focus == 1 ? g_name : P.t[sel_i].text; int mx = g_focus == 1 ? 24 : 30, n = slen(s);
        if (g_focus == 2 && (sel_k != 2 || sel_i >= P.nt)) { g_focus = 0; return true; }
        if (k == 8) { if (n) { s[n - 1] = 0; if (g_focus == 2) ver++; } }
        else if (k == 13 || k == 10 || k == 27) g_focus = 0;
        else if (k >= 32 && k < 127 && n < mx && (g_focus == 2 || (k >= 'a' && k <= 'z') || (k >= 'A' && k <= 'Z') || (k >= '0' && k <= '9') || k == '-' || k == '_' || k == ' ')) { s[n] = (char)k; s[n + 1] = 0; if (g_focus == 2) ver++; }
        return true;
    }
    switch (k) {
        case ' ': if (g_play) stop_play(); else start_play(); break;
        case 3: step_frames(-1); break;
        case 4: step_frames(1); break;
        case 1: jump_edge(-1); break;
        case 2: jump_edge(1); break;
        case 16: case 127: do_delete(); break;
        case 's': case 'S': do_split(); break;
        case 'd': case 'D': do_dup(); break;
        case 't': case 'T': add_title(); break;
        case 'u': case 'U': do_undo(); break;
        case 'y': case 'Y': do_redo(); break;
        case 'e': case 'E': exp_start(); break;
        default: return false;
    }
    return true;
}
// once a second: keeps the playhead moving even if nothing else repaints, and fades old messages
static bool v_tick(GWin* w) { (void)w; return g_open && (g_play || X.st || (ticks - msg_tk >= 600 && ticks - msg_tk < 700)); }
// opens the window: allocates the buffers
static void v_init(GWin* w) {
    (void)w;
    g_open = true; g_ok = false; dmode = D_NONE; g_focus = 0; g_play = false; g_feeding = false; X.st = 0; pv_fr = -1; un = rn = 0; msg_t[0] = 0;
    unsigned pix = VID_MAX_W * VID_MAX_H * 4;
    g_p = (unsigned*)kmalloc(pix); g_b = (unsigned*)kmalloc(pix); g_src = (unsigned*)kmalloc(pix);
    g_th = (unsigned*)kmalloc(MAXC * TW * TH * 4); g_cb = (unsigned char*)kmalloc(CB_MAX); g_jb = (unsigned char*)kmalloc(CB_MAX);
    g_aux = (unsigned char*)kmalloc(32768); g_idx = (unsigned*)kmalloc((MAXFRAMES + 2) * 4);
    ust = (Proj*)kmalloc(sizeof(Proj) * MAXU); rst = (Proj*)kmalloc(sizeof(Proj) * MAXU); bin = (Bin*)kmalloc(sizeof(Bin) * MAXBIN);
    g_ok = g_p && g_b && g_src && g_th && g_cb && g_jb && g_aux && g_idx && ust && rst && bin;
    for (int i = 0; i < MAXC; i++) thkey[i] = 0;
    if (g_ok) { bin_tab = 0; bin_refresh(); relayout(); }
}
// closes the window: stops sound/export and gives the memory back
static void v_close(GWin* w) {
    (void)w;
    if (X.st) exp_abort("Export cancelled");
    stop_play(); g_open = false; g_ok = false;
    void* b[11] = { g_p, g_b, g_src, g_th, g_cb, g_jb, g_aux, g_idx, ust, rst, bin };
    for (int i = 0; i < 11; i++) if (b[i]) kfree(b[i]);
    g_p = g_b = g_src = g_th = 0; g_cb = g_jb = g_aux = 0; g_idx = 0; ust = rst = 0; bin = 0;
}

const GApp gapp_video = { "Video Editor", icon16_notes, PW, PH, v_init, v_draw, v_click, v_move, v_release, v_key, v_tick, v_close };
