// XIE Assistant app: a chat window for the built-in assistant (the brain lives in gfx_assist_*.cpp).
//   - this file = the window (header orb, chat bubbles, typing animation, chips, input box) + the OS bridge (AssistOS table)
//   - keys: type + Enter send; Up/Down = command history; PgUp/PgDn scroll; Esc clears the line; Left/Right/Home/End/Del edit
//   - the conversation lives in RAM only. "save chat" writes /Documents/assistant-log.txt, nothing else is ever stored.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"
#include "gfx_assist.h"
#include "gfx_fat.h"
#include "gfx_audio.h"

extern volatile unsigned int ticks;                 // 100 per second (kernel.cpp)
void shell_datetime(int* y, int* mo, int* d, int* h24, int* mi, int* s);
// This app runs in ring 3 (see ua.h): machine state and settings come from / go to the kernel through the checked UAS_SYS call.

#define PW 560
#define PH 480
#define HEAD_H 54            // header strip with the orb
#define CHAT_Y 54            // chat area: y 54 .. 402
#define CHAT_H 348
#define CHIP_Y 410
#define IN_Y 442
#define WRAP 44              // characters per bubble line
#define LINE_H 18
#define MAXMSG 40
#define ARENA 6000

// ======================================================================================================================
// 1. the OS bridge: everything the brain may ask the machine to do
// ======================================================================================================================
static int a_slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void a_cpy(char* d, const char* s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static char a_lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

static unsigned os_ticks() { return ticks; }
static void os_open(int a) { u_win_open(a); }                   // the kernel opens / closes the window a moment later (never inside this app's own event)
static void os_close(int a) { u_win_close(a); }
static int os_windows(int* apps, int max) { int n = u_win_count(); if (n > max) n = max; int k = 0; for (int i = 0; i < n; i++) { const UaSysWin* w = u_win_at(i); if (w) apps[k++] = w->app; } return k; }
static bool os_app_open(int a) { int ap[32]; int n = os_windows(ap, 32); for (int i = 0; i < n; i++) if (ap[i] == a) return true; return false; }
static bool os_min(int a) { if (!os_app_open(a)) return false; u_win_min(a); return true; }
static void os_heap(unsigned* used_kb, unsigned* total_kb) { const UaSys* u = u_sys(); *used_kb = u->heap_used / 1024; *total_kb = u->heap_total / 1024; }
static void sync_security() {                                    // what "security status" reports: copied from the kernel before every answer
    const UaSys* u = u_sys();
    g_security.login_gate = u->sec_login_gate; g_security.sandbox = u->sec_sandbox; g_security.sandboxed_programs = u->sec_sandboxed;
    g_security.encryption = u->sec_encryption; g_security.network = u->sec_network; g_security.firewall = u->sec_firewall;
    for (int i = 0; i < 48; i++) g_security.note[i] = u->sec_note[i];
}
static void os_disk(unsigned* f, unsigned* t) { *f = 0; *t = 0; if (fat_ok()) { *f = fat_free_kb() / 1024; *t = fat_total_kb() / 1024; } }
static int os_get_vol() { return u_sys()->volume; }
static void os_set_vol(int v) { u_set_volume(v); }
static int os_get_mouse() { return u_sys()->mouse; }
static void os_set_mouse(int v) { u_set_mouse(v); }
static int os_get_wall() { int p = u_sys()->wp_preset; return p == 6 ? -1 : p; }
static void os_set_wall(int p) { u_set_wallpaper(p); }

// walk a folder: calls cb(full path, is_dir, size) for each entry; depth 0 = only this folder
static bool g_stop; static int g_budget;
static void walk_dir(const char* path, unsigned cluster, int depth, AssistWalkCb cb, void* u) {
    FatEntry e[6]; int skip = 0;
    for (;;) {
        int n = fat_list_range(cluster, skip, e, 6);
        if (n <= 0) break;
        for (int i = 0; i < n && !g_stop; i++) {
            if (--g_budget < 0) { g_stop = true; return; }
            char full[100]; int l = a_slen(path); a_cpy(full, path, 100);
            if (l > 1 && l < 98) { full[l++] = '/'; full[l] = 0; } else if (l == 0) { full[l++] = '/'; full[l] = 0; }
            a_cpy(full + a_slen(full), e[i].name, 100 - a_slen(full));
            bool dir = (e[i].attr & FAT_DIR) != 0;
            if (!cb(full, dir, e[i].size, u)) { g_stop = true; return; }
            if (dir && depth > 0) walk_dir(full, e[i].cluster, depth - 1, cb, u);
        }
        skip += n; if (n < 6 || g_stop) break;
    }
}
static void os_walk(const char* path, int depth, AssistWalkCb cb, void* user) {
    if (!fat_ok()) return;
    FatEntry r; if (!fat_resolve(path, &r)) return;
    g_stop = false; g_budget = 500;
    walk_dir(path[1] ? path : "", r.cluster, depth, cb, user);
}
// notes: /Documents/notes.txt, one "- text" line per note
static char nbuf[3072];
static bool ensure_docs() { FatEntry e; if (fat_resolve("/Documents", &e)) return true; unsigned c; return fat_mkdir(fat_root(), "Documents", &c); }
static bool os_note_append(const char* text) {
    if (!fat_ok() || !ensure_docs()) return false;
    unsigned got = 0; int n = 0;
    if (fat_read_file("/Documents/notes.txt", nbuf, sizeof(nbuf) - 1, &got)) n = (int)got;
    int add = a_slen(text) + 3;
    if (n + add > (int)sizeof(nbuf) - 2) {                 // too long: drop the oldest lines
        int cut = n + add - ((int)sizeof(nbuf) - 2) ; while (cut < n && nbuf[cut - 1] != '\n') cut++;
        for (int i = cut; i < n; i++) nbuf[i - cut] = nbuf[i]; n -= cut;
    }
    if (n > 0 && nbuf[n - 1] != '\n') nbuf[n++] = '\n';
    nbuf[n++] = '-'; nbuf[n++] = ' '; for (const char* p = text; *p && n < (int)sizeof(nbuf) - 2; p++) nbuf[n++] = *p; nbuf[n++] = '\n';
    return fat_write_file("/Documents/notes.txt", nbuf, (unsigned)n);
}
static int os_note_read(char* buf, int max) {
    unsigned got = 0; if (!fat_ok() || !fat_read_file("/Documents/notes.txt", nbuf, sizeof(nbuf) - 1, &got) || !got) return 0;
    int st = (int)got > max - 1 ? (int)got - (max - 1) : 0;
    while (st > 0 && st < (int)got && nbuf[st - 1] != '\n') st++;
    int n = 0; for (int i = st; i < (int)got && n < max - 1; i++) buf[n++] = nbuf[i];
    while (n > 0 && buf[n - 1] == '\n') n--;
    buf[n] = 0; return n;
}
static bool os_play(const char* file) { media_request_file(file); gwin_open(GA_MEDIA); return true; }
static void os_pause(bool p) { audio_pause(p); }
static void os_stop() { audio_stop(); }
static bool ext_is(const char* name, const char* ext) { int l = a_slen(name), e = a_slen(ext); if (l <= e) return false; for (int i = 0; i < e; i++) if (a_lc(name[l - e + i]) != ext[i]) return false; return name[l - e - 1] == '.'; }
static bool os_open_file(const char* path) {
    FatEntry e; if (!fat_ok() || !fat_resolve(path, &e)) return false;
    char dirp[100]; a_cpy(dirp, path, 100); int l = a_slen(dirp); while (l > 1 && dirp[l - 1] != '/') l--; dirp[l > 1 ? l - 1 : 1] = 0;
    if (ext_is(e.name, "jpg") || ext_is(e.name, "jpeg") || ext_is(e.name, "bmp")) { pictures_request_file(e.dir, e.name, dirp); gwin_open(GA_PICTURES); return true; }
    if (ext_is(e.name, "txt") || ext_is(e.name, "md") || ext_is(e.name, "log") || ext_is(e.name, "ini") || ext_is(e.name, "cpp") || ext_is(e.name, "c") || ext_is(e.name, "h")) { notepad_request_file(path); gwin_open(GA_NOTEPAD); return true; }
    if (ext_is(e.name, "wav") || ext_is(e.name, "xvd")) { media_request_file(e.name); gwin_open(GA_MEDIA); return true; }
    return false;
}
static void os_beep(int hz, int cs) { u_beep(hz, cs); }
static bool os_save_name(const char* n) { return u_set_aname(n); }
static bool os_save_chat(); static void os_clear_chat();
static const AssistOS os_table = {
    os_ticks, os_open, os_close, os_min, os_app_open, os_windows, shell_datetime, os_heap, os_disk, os_get_vol, os_set_vol, os_get_mouse, os_set_mouse,
    os_get_wall, os_set_wall, os_walk, os_note_append, os_note_read, os_play, os_pause, os_stop, os_open_file, os_beep, os_save_name, os_save_chat, os_clear_chat };

// ======================================================================================================================
// 2. the chat: messages in RAM (a ring of MAXMSG entries), the input line and its history
// ======================================================================================================================
struct Msg { bool mine; char text[300]; };
static Msg msgs[MAXMSG];
static int msg_count = 0;                 // how many messages are stored (max MAXMSG, oldest dropped)
static int chat_scroll = 0;               // lines scrolled up from the bottom
static char input[200]; static int in_len = 0, in_cur = 0;
static char hist[8][200]; static int hist_n = 0, hist_pos = -1;
static int orb_phase = 0;                 // pulsing animation
static int think = 0;                     // >0 while the "typing" animation plays
static bool started = false;

static void add_msg(bool mine, const char* t) {
    if (msg_count == MAXMSG) { for (int i = 1; i < MAXMSG; i++) msgs[i - 1] = msgs[i]; msg_count--; }
    msgs[msg_count].mine = mine; a_cpy(msgs[msg_count].text, t, 300); msg_count++; chat_scroll = 0;
}
static bool os_save_chat() {                         // "save chat": the only time the conversation is written anywhere
    static char t[ARENA]; int n = 0;
    for (int i = 0; i < msg_count && n < ARENA - 330; i++) {
        const char* who = msgs[i].mine ? "You: " : "Assistant: ";
        for (const char* p = who; *p; p++) t[n++] = *p;
        for (const char* p = msgs[i].text; *p && n < ARENA - 4; p++) t[n++] = *p;
        t[n++] = '\n';
    }
    unsigned int c; fat_mkdir(fat_root(), "Documents", &c);
    return fat_write_file("/Documents/assistant-log.txt", t, (unsigned)n);
}
static void os_clear_chat() { msg_count = 0; chat_scroll = 0; }

static void send_line() {                            // Enter pressed: ask the brain and show the answer
    if (in_len == 0) return;
    input[in_len] = 0; add_msg(true, input);
    if (hist_n < 8) hist_n++; for (int i = hist_n - 1; i > 0; i--) a_cpy(hist[i], hist[i - 1], 200);
    a_cpy(hist[0], input, 200); hist_pos = -1;
    static char out[300]; out[0] = 0;
    sync_security();
    int n = assist_reply(input, out, 300);
    if (n <= 0 || !out[0]) a_cpy(out, "I have no answer for that yet.", 300);
    if (msg_count > 0 && out[0]) add_msg(false, out);
    in_len = in_cur = 0; input[0] = 0; think = 6;
}

static void as_init(GWin* w) {
    (void)w;
    if (!started) {
        started = true; os_clear_chat();
        assist_set_os(&os_table);
        if (u_sys()->aname[0]) assist_set_name(u_sys()->aname);
        static char g[300]; assist_greeting(g, 300); add_msg(false, g);
    }
}

// one line of text wrapped into bubble lines: returns how many lines it needs
static int wrap_lines(const char* t, int start[], int len[], int maxl) {
    int n = 0, i = 0, l = a_slen(t);
    while (i < l && n < maxl) {
        int e = i, last = -1;
        while (e < l && e - i < WRAP && t[e] != '\n') { if (t[e] == ' ') last = e; e++; }
        if (e < l && t[e] != '\n' && last > i) e = last;
        start[n] = i; len[n] = e - i; n++;
        i = e; if (i < l && (t[i] == ' ' || t[i] == '\n')) i++;
    }
    if (n == 0) { start[0] = 0; len[0] = 0; n = 1; }
    return n;
}

static void as_draw(GWin* w, int cx, int cy) {
    (void)w;
    gfx_fill(cx, cy, PW, PH, 0x0C0F13);
    gfx_fill(cx, cy, PW, HEAD_H, 0x111519); gfx_fill(cx, cy + HEAD_H - 1, PW, 1, 0x1C2127);          // header
    int pulse = orb_phase < 16 ? orb_phase : 31 - orb_phase;                       // 0..15..0
    gfx_fill(cx + 22, cy + 22, 10, 10, 0x2A323A + pulse * 0x040404);               // quiet status dot that breathes a little
    gfx_fill(cx + 24, cy + 24, 6, 6, 0xC8CDD4);
    gfx_text_bold(cx + 48, cy + 10, assist_name(), 0xE6E9ED, -1);
    gfx_text(cx + 48, cy + 30, think ? "typing..." : "offline - security tutor, nothing leaves this PC", 0x6B7480, -1);
    // chat area: draw from the bottom up so the newest message is visible
    gfx_clip(cx, cy + CHAT_Y, PW, CHAT_H);
    int y = cy + CHAT_Y + CHAT_H - 6 + chat_scroll * LINE_H;
    for (int m = msg_count - 1; m >= 0; m--) {
        static int st[24], ln[24];
        int n = wrap_lines(msgs[m].text, st, ln, 24);
        int bh = n * LINE_H + 12; y -= bh + 8;
        if (y + bh < cy + CHAT_Y) break;
        int bw = 0; for (int i = 0; i < n; i++) if (ln[i] > bw) bw = ln[i]; bw = bw * 8 + 24;
        int bx = msgs[m].mine ? cx + PW - bw - 14 : cx + 14;
        if (msgs[m].mine) gfx_blend_gv(bx, y, bw, bh, 0xE6E9ED, 0xE6E9ED, 255, 255, 8, 8);
        else { gfx_blend_gv(bx, y, bw, bh, 0x2A323A, 0x2A323A, 255, 255, 8, 8); gfx_blend_gv(bx + 1, y + 1, bw - 2, bh - 2, 0x161B21, 0x161B21, 255, 255, 7, 7); }
        for (int i = 0; i < n; i++) { char tmp[WRAP + 2]; int k = 0; for (; k < ln[i] && k < WRAP; k++) tmp[k] = msgs[m].text[st[i] + k]; tmp[k] = 0; gfx_text(bx + 12, y + 6 + i * LINE_H, tmp, msgs[m].mine ? 0x0B0D10 : 0xC8CDD4, -1); }
    }
    gfx_noclip();
    // quick-action chips
    static const char* chips[4] = { "time", "status", "open files", "help" };
    int x = cx + 14;
    for (int i = 0; i < 4; i++) { int cw = a_slen(chips[i]) * 8 + 20; gfx_blend_gv(x, cy + CHIP_Y, cw, 24, 0x2A323A, 0x2A323A, 255, 255, 10, 10); gfx_blend_gv(x + 1, cy + CHIP_Y + 1, cw - 2, 22, 0x14181D, 0x14181D, 255, 255, 9, 9); gfx_text(x + 10, cy + CHIP_Y + 4, chips[i], 0x8A939E, -1); x += cw + 8; }
    // input box
    gfx_blend_gv(cx + 10, cy + IN_Y, PW - 62, 30, 0x2A323A, 0x2A323A, 255, 255, 6, 6); gfx_blend_gv(cx + 11, cy + IN_Y + 1, PW - 64, 28, 0x0B0D10, 0x0B0D10, 255, 255, 5, 5);
    int vis = (PW - 86) / 8, off = in_cur > vis - 1 ? in_cur - (vis - 1) : 0; char tmp[80]; int k = 0;
    for (; k < vis && off + k < in_len; k++) tmp[k] = input[off + k]; tmp[k] = 0;
    gfx_text(cx + 20, cy + IN_Y + 7, tmp, 0xE6E9ED, -1);
    // round send button (silver disc with a dark arrow)
    { int bx = cx + PW - 46, by = cy + IN_Y + 2;
      gfx_blend_gv(bx, by, 26, 26, in_len > 0 ? 0xC8CDD4 : 0x2A323A, in_len > 0 ? 0xC8CDD4 : 0x2A323A, 255, 255, 13, 13);
      unsigned int ac = in_len > 0 ? 0x0B0D10 : 0x6B7480;
      gfx_fill(bx + 12, by + 7, 2, 12, ac);                                                     // shaft
      for (int i = 0; i < 5; i++) { gfx_fill(bx + 12 - i, by + 7 + i, 1, 1, ac); gfx_fill(bx + 13 + i, by + 7 + i, 1, 1, ac); }   // head
    }
    if ((orb_phase & 8) == 0) gfx_fill(cx + 20 + (in_cur - off) * 8, cy + IN_Y + 6, 2, 18, 0xC8CDD4);
}

static bool as_click(GWin* w, int x, int y) {
    (void)w;
    if (y >= CHIP_Y && y < CHIP_Y + 24) {
        static const char* chips[4] = { "what time is it", "system status", "open files", "what can you do" };
        static const char* lab[4] = { "time", "status", "open files", "help" };
        int cxp = 14;
        for (int i = 0; i < 4; i++) { int cw = a_slen(lab[i]) * 8 + 20; if (x >= cxp && x < cxp + cw) { a_cpy(input, chips[i], 200); in_len = in_cur = a_slen(input); send_line(); return true; } cxp += cw + 8; }
    }
    if (y >= IN_Y && y < IN_Y + 30 && x >= PW - 46 && x < PW - 20) { send_line(); return true; }
    return false;
}

static bool as_key(GWin* w, int k) {
    (void)w;
    if (k == 13 || k == '\n') { send_line(); return true; }
    if (k == 8) { if (in_cur > 0) { for (int i = in_cur - 1; i < in_len; i++) input[i] = input[i + 1]; in_cur--; in_len--; } return true; }
    if (k == 16) { if (in_cur < in_len) { for (int i = in_cur; i < in_len; i++) input[i] = input[i + 1]; in_len--; } return true; }
    if (k == 27) { in_len = in_cur = 0; input[0] = 0; return true; }
    if (k == 3) { if (in_cur > 0) in_cur--; return true; }
    if (k == 4) { if (in_cur < in_len) in_cur++; return true; }
    if (k == 14) { in_cur = 0; return true; }
    if (k == 15) { in_cur = in_len; return true; }
    if (k == 1) { if (hist_pos + 1 < hist_n) { hist_pos++; a_cpy(input, hist[hist_pos], 200); in_len = in_cur = a_slen(input); } return true; }
    if (k == 2) { if (hist_pos > 0) { hist_pos--; a_cpy(input, hist[hist_pos], 200); } else { hist_pos = -1; input[0] = 0; } in_len = in_cur = a_slen(input); return true; }
    if (k == 17) { chat_scroll += 5; return true; }
    if (k == 18) { chat_scroll -= 5; if (chat_scroll < 0) chat_scroll = 0; return true; }
    if (k >= 32 && k < 127 && in_len < 190) { for (int i = in_len; i > in_cur; i--) input[i] = input[i - 1]; input[in_cur++] = (char)k; input[++in_len] = 0; return true; }
    return false;
}

static bool as_tick(GWin* w) {                       // once a second while the window is open: show fired reminders
    (void)w;
    static char note[300];
    bool changed = false;
    assist_background_tick();                         // reminders also fire from here (the kernel sends a tick every second even when this window is closed)
    orb_phase = (orb_phase + 3) & 31; if (think > 0) { think = 0; changed = true; }   // once a second: the orb pulses, 'typing...' clears
    while (assist_take_notice(note, 300) > 0) { add_msg(false, note); u_beep(880, 20); changed = true; }
    return true;
}
bool assist_fast_tick() {                            // ~10 times a second from the shell (animation); returns true if a redraw is needed
    orb_phase = (orb_phase + 1) & 31; if (think > 0) think--; return true;
}
void assist_background() { assist_background_tick(); }

const GApp gapp_assist = { "Assistant", icon16_notes, PW, PH, as_init, as_draw, as_click, 0, 0, as_key, as_tick, 0 };
