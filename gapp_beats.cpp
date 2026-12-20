// XIE Beats: a small beat maker. 16 steps, six rows (Kick, Snare, Hat, Clap, Bass, Lead), tempo 60..200.
// It runs ONLY in a sandbox box (ring 3). The sound is made here, sample by sample, with integer math, and handed to the sound card
// through the checked "feed" calls (the same ones the Video Editor preview uses). Nothing is read from or written to disk.
//
// How the sound is made (22050 Hz, stereo, 16 bit): one bar is 16 steps. For any sample number s we know which step it is in and how far
// into that step it is. Each sounding row looks back a few steps to see if a hit started recently and adds that hit's sound.
// So the sound is a pure function of (pattern, tempo, s): no state is kept between chunks.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"
#include "gfx_audio.h"
#ifdef UAPP_BUILD
#include "uapp_rt.h"
#endif

#define BT_W 560
#define BT_H 356
#define STEPS 16
#define ROWS 6
#define RATE 22050

static unsigned char grid[ROWS][STEPS];      // 0 = off; drums 1 = on; Bass and Lead 1..5 = which note
static int bpm = 110;
static bool playing = false;                 // we handed sound to the card and it is (or should be) playing
static unsigned feed_total = 0;              // how many bytes of sound this play may hold in all (30 minutes)
static char msg_text[80];
static int demo_no = 0;

static const char* const row_name[ROWS] = { "Kick", "Snare", "Hat", "Clap", "Bass", "Lead" };
static const unsigned int row_col[ROWS] = { 0xD04040, 0xE09030, 0xC8B828, 0x40A060, 0x3070D0, 0x9050C0 };
static const int bass_hz[6] = { 0, 55, 65, 73, 82, 98 };            // A1 C2 D2 E2 G2 (A minor pentatonic)
static const int lead_hz[6] = { 0, 262, 294, 330, 392, 440 };       // C4 D4 E4 G4 A4

// ---------------------------------------------------------------- sound ----
static inline int imin(int a, int b) { return a < b ? a : b; }
static int sps() { return (RATE * 15) / bpm; }                       // samples per step (a 16th note): 22050 * 60 / (bpm * 4)

static int noise(unsigned x) {                                       // cheap deterministic noise, -32768..32767
    x *= 2654435761u; x ^= x >> 15; x *= 2246822519u; x ^= x >> 13;
    return (int)(x & 0xFFFF) - 32768;
}
static unsigned cyc16(unsigned ft) { return ((ft % RATE) * 65536u) / RATE; }     // ft = frequency * samples -> position in the cycle, 0..65535
static int sine(unsigned ph) {                                       // a parabola that looks like a sine: -32768..32768
    int x = (int)(ph & 0xFFFF); bool neg = x >= 32768; int u = neg ? x - 32768 : x;
    int y = (u * (32768 - u)) >> 13;
    return neg ? -y : y;
}
static int square(unsigned ph) { return (ph & 0xFFFF) < 32768 ? 20000 : -20000; }
static int tri(unsigned ph) { int x = (int)(ph & 0xFFFF); int y = x < 32768 ? x : 65535 - x; return (y - 16384) * 2; }   // -32768..32766

// one hit of row r, t samples after it started. Returns about -32768..32767 (the caller scales it).
static int voice(int r, int t, int note, int step_len) {
    switch (r) {
    case 0: {                                                        // kick: a sine that falls from 150 Hz to 45 Hz in 0.12 s, gone after 0.30 s
        const int T = 2650, L = 6600; if (t >= L) return 0;
        int tt = imin(t, T);
        unsigned ft = (unsigned)(45 * t + 105 * (tt - (tt * tt) / (2 * T)));
        return (sine(cyc16(ft)) * (L - t)) / L;
    }
    case 1: {                                                        // snare: noise + a 180 Hz body, 0.18 s
        const int L = 3960; if (t >= L) return 0;
        int n = noise((unsigned)t + 77u), b = sine(cyc16((unsigned)(180 * t)));
        return ((n / 2 + b / 3) * (L - t)) / L;
    }
    case 2: {                                                        // hat: bright noise (difference of neighbours), 0.05 s
        const int L = 1100; if (t >= L) return 0;
        int n = noise((unsigned)t + 311u) - noise((unsigned)t + 310u);
        return ((n / 2) * (L - t)) / L;
    }
    case 3: {                                                        // clap: three quick noise bursts, then a tail, 0.2 s
        const int L = 4400; if (t >= L) return 0;
        int n = noise((unsigned)t + 913u);
        if (t < 1980) { int local = t % 660; return (n / 2 * (660 - local)) / 660; }          // three quick bursts
        return (n / 4 * (L - t)) / (L - 1980);                                                 // then a soft tail
    }
    case 4: {                                                        // bass: a square wave that fades over about two steps
        int hz = bass_hz[note > 5 ? 5 : note]; int L = step_len * 3; if (!hz || t >= L) return 0;
        return (square(cyc16((unsigned)(hz * t))) * (L - t)) / L;
    }
    default: {                                                       // lead: a triangle wave that fades over about two steps
        int hz = lead_hz[note > 5 ? 5 : note]; int L = step_len * 3; if (!hz || t >= L) return 0;
        return (tri(cyc16((unsigned)(hz * t))) * (L - t)) / L;
    }
    }
}
static int voice_len(int r, int step_len) {                          // how long a hit of row r can still be heard
    static const int fixed[4] = { 6600, 3960, 1100, 4400 };
    return r < 4 ? fixed[r] : step_len * 3;
}
static const int row_vol[ROWS] = { 22000, 14000, 5000, 10000, 8000, 6000 };    // 0..32768 scale

// the sound sample number s (mono)
static int sample_at(unsigned s) {
    int sl = sps(); unsigned bar = (unsigned)sl * STEPS;
    unsigned pos = s % bar; int c = (int)(pos / (unsigned)sl); int tt = (int)(pos % (unsigned)sl);
    int acc = 0;
    for (int r = 0; r < ROWS; r++) {
        int len = voice_len(r, sl), back = len / sl + 1;
        for (int k = 0; k <= back && k < STEPS; k++) {
            int j = (c - k + STEPS) % STEPS;
            int note = grid[r][j];
            if (!note) continue;
            int t = k * sl + tt;
            if (t >= len) break;
            acc += (voice(r, t, note, sl) * (row_vol[r] / 256)) / 128;
        }
    }
    if (acc > 32767) acc = 32767; else if (acc < -32768) acc = -32768;
    return acc;
}

#ifdef UAPP_BUILD
// hands sound to the kernel until it holds everything up to byte offset "upto" (the sound card pulls from there)
static void feed_fill(unsigned upto) {
    static unsigned char fb[8192];
    for (int guard = 0; guard < 64; guard++) {
        unsigned e = u_feed_end();
        if (e >= upto || e >= feed_total) return;
        unsigned n = feed_total - e; if (n > sizeof(fb)) n = sizeof(fb); n &= ~3u;
        if (!n) return;
        short* o = (short*)fb; unsigned s = e / 4;
        for (unsigned i = 0; i < n / 4; i++) { short v = (short)sample_at(s + i); o[2 * i] = v; o[2 * i + 1] = v; }
        if (u_feed_push(fb, n) < 0) return;
    }
}
#endif

static void stop_play() {
#ifdef UAPP_BUILD
    if (playing) audio_stop();
    u_fast(false);
#endif
    playing = false;
}
static void say(const char* t) { int i = 0; for (; t[i] && i < 79; i++) msg_text[i] = t[i]; msg_text[i] = 0; }
static void start_play() {
#ifdef UAPP_BUILD
    if (audio_playing() && !playing) { say("Stop the Media Player first."); return; }
    if (playing) audio_stop();
    feed_total = (unsigned)RATE * 4u * 60u * 30u;
    u_feed_reset(0);
    feed_fill(196608);                                               // about 2 s of sound is ready before the card starts
    if (u_feed_begin(RATE, 2, feed_total) == AUDIO_OK) { playing = true; msg_text[0] = 0; u_fast(true); }
    else say("No sound card found. (QEMU needs -device sb16.)");
#else
    say("Beats needs its sandbox box.");
#endif
}

// ----------------------------------------------------------- patterns ----
static void set_row(int r, const char* p) { for (int i = 0; i < STEPS; i++) { char c = p[i]; grid[r][i] = (c >= '1' && c <= '9') ? (unsigned char)(c - '0') : (c == 'x' ? 1 : 0); } }
static void load_demo(int n) {
    for (int r = 0; r < ROWS; r++) for (int i = 0; i < STEPS; i++) grid[r][i] = 0;
    if (n == 0) {         // four on the floor
        set_row(0, "x...x...x...x..."); set_row(1, "....x.......x..."); set_row(2, "..x...x...x...x."); set_row(3, "................");
        set_row(4, "1..1..2.1..1..3."); set_row(5, "................");
    } else if (n == 1) {  // hip hop
        set_row(0, "x.....x...x....."); set_row(1, "....x.......x..."); set_row(2, "x.x.x.x.x.x.x.xx"); set_row(3, "............x...");
        set_row(4, "1.....1...2.3..."); set_row(5, "............4.3.");
    } else {              // melody
        set_row(0, "x...x...x...x..."); set_row(1, "........x......."); set_row(2, "x.x.x.x.x.x.x.x."); set_row(3, "....x.......x...");
        set_row(4, "1.......3.......");  set_row(5, "1.3.4...5.4.3.2.");
    }
}

// --------------------------------------------------------------- window ----
#define GX 80
#define GY 52
#define CW 26
#define CH 32
static int cell_x(int i) { return GX + i * (CW + 2) + (i / 4) * 6; }
static int cell_y(int r) { return GY + r * (CH + 2); }

static void num(char* d, int v) { char t[12]; int n = 0; if (v == 0) t[n++] = '0'; while (v > 0) { t[n++] = (char)('0' + v % 10); v /= 10; } int k = 0; while (n) d[k++] = t[--n]; d[k] = 0; }

static void btn(int x, int y, int w, int h, const char* label, bool lit) {
    gfx_fill(x, y, w, h, lit ? 0xB8D8F8 : 0xE4EAF2);
    gfx_rect(x, y, w, h, 0x6A7C94);
    gfx_text(x + (w - gfx_text_width(label)) / 2, y + (h - 16) / 2, label, 0x101820, -1);
}

static void b_init(GWin* w) { (void)w; load_demo(0); demo_no = 0; bpm = 110; msg_text[0] = 0; playing = false; }

static int play_step() {                                             // the step that is sounding now, or -1
#ifdef UAPP_BUILD
    if (!playing) return -1;
    if (!audio_playing()) { playing = false; u_fast(false); return -1; }
    unsigned ms = audio_millis();
    unsigned s = (ms / 1000) * RATE + ((ms % 1000) * RATE) / 1000;
    int sl = sps();
    return (int)((s % ((unsigned)sl * STEPS)) / (unsigned)sl);
#else
    return -1;
#endif
}

static void b_draw(GWin* w, int cx, int cy) {
    (void)w;
    gfx_fill(cx, cy, BT_W, BT_H, 0xEEF2F8);
    gfx_fill(cx, cy, BT_W, 40, 0xDCE6F2);
    gfx_rect(cx, cy + 40, BT_W, 1, 0x9AAAC0);
    btn(cx + 10, cy + 8, 72, 24, playing ? "Stop" : "Play", playing);
    btn(cx + 96, cy + 8, 24, 24, "-", false);
    char t[24]; t[0] = 0; num(t, bpm); int l = 0; while (t[l]) l++; t[l++] = ' '; t[l++] = 'B'; t[l++] = 'P'; t[l++] = 'M'; t[l] = 0;
    gfx_text(cx + 128, cy + 12, t, 0x101820, -1);
    btn(cx + 196, cy + 8, 24, 24, "+", false);
    btn(cx + 240, cy + 8, 64, 24, "Clear", false);
    btn(cx + 314, cy + 8, 80, 24, "Demo", false);
    btn(cx + 404, cy + 8, 52, 24, "Save", false);
    btn(cx + 460, cy + 8, 52, 24, "Load", false);
    int ph = play_step();
    for (int r = 0; r < ROWS; r++) {
        gfx_text(cx + 10, cy + cell_y(r) + 8, row_name[r], 0x203040, -1);
        for (int i = 0; i < STEPS; i++) {
            int x = cx + cell_x(i), y = cy + cell_y(r); int v = grid[r][i];
            unsigned int col = v ? row_col[r] : ((i / 4) % 2 == 0 ? 0xC4CFDC : 0xD4DCE8);
            gfx_fill(x, y, CW, CH, col);
            if (v && r >= 4) { char d[2] = { (char)('0' + v), 0 }; gfx_text(x + 9, y + 8, d, 0xFFFFFF, -1); }
            if (i == ph) gfx_rect(x, y, CW, CH, 0x101820); else gfx_rect(x, y, CW, CH, 0x8A9AB0);
        }
    }
    if (ph >= 0) gfx_fill(cx + cell_x(ph), cy + GY + ROWS * (CH + 2), CW, 4, 0x101820);
    int ty = cy + GY + ROWS * (CH + 2) + 14;
    gfx_text(cx + 10, ty, "Click a square to switch it on or off.", 0x203040, -1);
    gfx_text(cx + 10, ty + 20, "Bass and Lead: click again to change the note (low to high, 1 to 5).", 0x203040, -1);
    gfx_text(cx + 10, ty + 40, "Space = play / stop.   Changes are heard after about two seconds.", 0x203040, -1);
    if (msg_text[0]) gfx_text(cx + 10, ty + 62, msg_text, 0x205080, -1);
#ifdef UAPP_BUILD
    if (playing && audio_playing()) feed_fill(u_feed_req() + 196608);
#endif
}

// one pattern file: "XBT1", the tempo, then the 96 squares. Saved to /Documents/beat.xbt (the kernel checks the name and the sizes).
static void save_beat() {
#ifdef UAPP_BUILD
    if (!u_drive_ok()) { say("No drive to save to."); return; }
    unsigned char f[4 + 1 + ROWS * STEPS]; f[0] = 'X'; f[1] = 'B'; f[2] = 'T'; f[3] = '1'; f[4] = (unsigned char)bpm;
    for (int r = 0; r < ROWS; r++) for (int i = 0; i < STEPS; i++) f[5 + r * STEPS + i] = grid[r][i];
    say(u_file_write("/Documents/beat.xbt", f, sizeof(f)) ? "Saved to /Documents/beat.xbt" : "Could not save the pattern.");
#endif
}
static void load_beat() {
#ifdef UAPP_BUILD
    unsigned char f[4 + 1 + ROWS * STEPS];
    int n = u_drive_ok() ? u_file_read("/Documents/beat.xbt", f, sizeof(f)) : -1;
    if (n != (int)sizeof(f) || f[0] != 'X' || f[1] != 'B' || f[2] != 'T' || f[3] != '1' || f[4] < 60 || f[4] > 200) { say("No saved pattern found."); return; }
    for (int r = 0; r < ROWS; r++) for (int i = 0; i < STEPS; i++) { unsigned char v = f[5 + r * STEPS + i]; grid[r][i] = v > (r < 4 ? 1 : 5) ? 0 : v; }   // a damaged file can not put nonsense in the grid
    bool was = playing; if (was) stop_play(); bpm = f[4]; if (was) start_play();
    say("Loaded /Documents/beat.xbt");
#endif
}
static void toggle_play() { if (playing) stop_play(); else start_play(); }

static bool b_click(GWin* w, int x, int y) {
    (void)w; msg_text[0] = 0;
    if (y >= 8 && y < 32) {
        if (x >= 10 && x < 82) { toggle_play(); return true; }
        if (x >= 96 && x < 120) { if (bpm > 60) { bpm -= 5; if (playing) { stop_play(); start_play(); } } return true; }
        if (x >= 196 && x < 220) { if (bpm < 200) { bpm += 5; if (playing) { stop_play(); start_play(); } } return true; }
        if (x >= 240 && x < 304) { for (int r = 0; r < ROWS; r++) for (int i = 0; i < STEPS; i++) grid[r][i] = 0; return true; }
        if (x >= 404 && x < 456) { save_beat(); return true; }
        if (x >= 460 && x < 512) { load_beat(); return true; }
        if (x >= 314 && x < 394) { demo_no = (demo_no + 1) % 3; load_demo(demo_no); return true; }
        return false;
    }
    for (int r = 0; r < ROWS; r++) for (int i = 0; i < STEPS; i++) {
        int cx = cell_x(i), cy = cell_y(r);
        if (x >= cx && x < cx + CW && y >= cy && y < cy + CH) {
            unsigned char& g = grid[r][i];
            if (r < 4) g = g ? 0 : 1; else g = (unsigned char)(g >= 5 ? 0 : g + 1);
            return true;
        }
    }
    return false;
}

static bool b_key(GWin* w, int key) { (void)w; if (key == ' ') { toggle_play(); return true; } return false; }
static bool b_tick(GWin* w) { (void)w; return playing; }
static void b_close(GWin* w) { (void)w; stop_play(); }

const GApp gapp_beats = { "Beats", icon16_notes, BT_W, BT_H, b_init, b_draw, b_click, 0, 0, b_key, b_tick, b_close };
