// XIE Notepad: a text editor that opens and saves files on the FAT32 drive.
//   Type to edit.  Arrows, Home, End, PgUp, PgDn move.  Backspace / Del delete.  Mouse click places the cursor.
//   Buttons: New, Open, Save, Save As.  Files without a folder go to /Documents.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_fat.h"
#include "gfx_assets.h"

extern volatile unsigned int ticks;

#define NW 700
#define NH 470
#define TOOL_H 34
#define STATUS_H 24
#define TX 8                                   // left edge of the text
#define TY (TOOL_H + 4)                        // top edge of the text
#define ROWS ((NH - TOOL_H - STATUS_H - 8) / 16)
#define COLS ((NW - 16 - 14) / 8)
#define MAXLEN 65535
#define MAXLINES 4096

static char buf[MAXLEN + 1];                   // the text
static int len = 0;
static int cur = 0;                            // cursor = number of characters before it
static int want_col = 0;                       // column Up/Down try to keep
static int top_line = 0, left_col = 0;         // scroll position
static char path[128];                         // "" = a new, unsaved file
static bool modified = false;
static int ls[MAXLINES + 1];                   // ls[i] = offset where line i starts
static int nlines = 1;

static int prompt = 0;                         // 0 none, 1 open, 2 save as
static char pbuf[100];
static int plen = 0;
static char msg[64];
static char req[128];                          // file the Files app asked us to open

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scpy(char* d, const char* s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static void say(const char* t) { scpy(msg, t, 64); }
static int num(char* o, unsigned v) { char t[12]; int n = 0, l = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } while (n) o[l++] = t[--n]; o[l] = 0; return l; }

static void index_lines() {
    nlines = 1; ls[0] = 0;
    for (int i = 0; i < len && nlines < MAXLINES; i++) if (buf[i] == '\n') ls[nlines++] = i + 1;
    ls[nlines] = len + 1;
}
static int line_of(int pos) {
    int lo = 0, hi = nlines - 1;
    while (lo < hi) { int mid = (lo + hi + 1) / 2; if (ls[mid] <= pos) lo = mid; else hi = mid - 1; }
    return lo;
}
static int line_len(int l) { int e = (l + 1 < nlines) ? ls[l + 1] - 1 : len; return e - ls[l]; }
static void scroll_to_cursor() {
    int l = line_of(cur), c = cur - ls[l];
    if (l < top_line) top_line = l;
    if (l >= top_line + ROWS) top_line = l - ROWS + 1;
    if (c < left_col) left_col = c;
    if (c >= left_col + COLS) left_col = c - COLS + 1;
}
static void changed() { modified = true; index_lines(); scroll_to_cursor(); }

static void insert_char(char c) {
    if (len >= MAXLEN) { say("The file is full (64 KB)"); return; }
    for (int i = len; i > cur; i--) buf[i] = buf[i - 1];
    buf[cur++] = c; len++; buf[len] = 0;
    changed(); want_col = cur - ls[line_of(cur)];
}
static void delete_back() {
    if (cur == 0) return;
    for (int i = cur - 1; i < len; i++) buf[i] = buf[i + 1];
    cur--; len--; changed(); want_col = cur - ls[line_of(cur)];
}
static void delete_fwd() {
    if (cur >= len) return;
    for (int i = cur; i < len; i++) buf[i] = buf[i + 1];
    len--; changed();
}
static void move_vert(int dl) {
    int l = line_of(cur) + dl;
    if (l < 0) { cur = 0; return; }
    if (l >= nlines) { cur = len; return; }
    int ll = line_len(l);
    cur = ls[l] + (want_col < ll ? want_col : ll);
}

// ---- files ----
static void normalise(const char* in, char* out) {         // "a.txt" -> "/Documents/a.txt"
    out[0] = 0;
    if (in[0] != '/') scpy(out, "/Documents/", 128);
    int l = slen(out); scpy(out + l, in, 128 - l);
}
static bool ensure_dirs(const char* p) {                   // makes the folders above the file if they do not exist yet
    unsigned int dir = fat_root();
    int i = 0;
    while (p[i]) {
        while (p[i] == '/') i++;
        char part[64]; int n = 0;
        while (p[i] && p[i] != '/' && n < 63) part[n++] = p[i++];
        part[n] = 0;
        if (!p[i]) break;                                  // the last part is the file name
        FatEntry e;
        if (fat_find(dir, part, &e)) { if (!(e.attr & FAT_DIR)) return false; dir = e.cluster; }
        else { unsigned int c; if (!fat_mkdir(dir, part, &c)) return false; dir = c; }
    }
    return true;
}
static bool load_file(const char* p) {
    FatEntry e;
    if (!fat_resolve(p, &e) || (e.attr & FAT_DIR)) { say("File not found"); return false; }
    if (e.size > MAXLEN) { say("The file is bigger than 64 KB"); return false; }
    unsigned int got = 0;
    if (e.size && !fat_read_file(p, buf, MAXLEN, &got)) { say("Could not read the file"); return false; }
    len = 0;
    for (unsigned i = 0; i < got; i++) {                   // drop Windows "\r" so lines end with a single "\n"
        char c = buf[i];
        if (c == '\r') continue;
        buf[len++] = c;
    }
    buf[len] = 0;
    cur = 0; top_line = 0; left_col = 0; want_col = 0; modified = false;
    scpy(path, p, 128); index_lines();
    say("Opened");
    return true;
}
static bool save_file(const char* p) {
    if (!fat_ok()) { say("No data drive"); return false; }
    if (!ensure_dirs(p) || !fat_write_file(p, buf, (unsigned)len)) { say("Could not save (is the name allowed?)"); return false; }
    scpy(path, p, 128); modified = false; say("Saved");
    return true;
}
static void new_file() { len = 0; buf[0] = 0; cur = 0; top_line = 0; left_col = 0; want_col = 0; path[0] = 0; modified = false; index_lines(); say(""); }
static void start_prompt(int kind) {
    prompt = kind;
    if (kind == 1) scpy(pbuf, "/Documents/", 100);
    else scpy(pbuf, path[0] ? path : "/Documents/untitled.txt", 100);
    plen = slen(pbuf);
}
static void do_save() { if (path[0]) save_file(path); else start_prompt(2); }

void notepad_k_request_file(const char* p) {                 // called by the Files app
    scpy(req, p, 128);
}
static void take_request() {
    if (!req[0]) return;
    char p[128]; scpy(p, req, 128); req[0] = 0;
    load_file(p);
}

// ---- drawing ----
static void button(int x, int y, int w, const char* t) {
    gfx_gradient_v(x, y, w, 24, 0xFDFEFF, 0xDCE6F2);
    gfx_rect(x, y, w, 24, 0x8CA2BD);
    gfx_text(x + (w - gfx_text_width(t)) / 2, y + 4, t, 0x14202E, -1);
}
static const int bx[4] = { 8, 68, 128, 188 };
static const int bw[4] = { 52, 52, 52, 80 };
static const char* const bt[4] = { "New", "Open", "Save", "Save As" };

static void np_draw(GWin* w, int cx, int cy) {
    (void)w;
    gfx_fill(cx, cy, NW, NH, 0xFFFFFF);
    gfx_gradient_v(cx, cy, NW, TOOL_H, 0xF4F8FD, 0xDCE6F2);
    gfx_hline(cx, cy + TOOL_H - 1, NW, 0xA9BBD2);
    for (int i = 0; i < 4; i++) button(cx + bx[i], cy + 5, bw[i], bt[i]);
    // name of the file
    const char* nm = path[0] ? path : "Untitled";
    char head[140]; head[0] = 0; scpy(head, nm, 100); if (modified) { int l = slen(head); head[l] = '*'; head[l + 1] = 0; }
    gfx_text(cx + 280, cy + 9, head, 0x203040, -1);
    // text
    index_lines();
    gfx_clip(cx, cy + TY, NW - 14, ROWS * 16);
    int cl = line_of(cur);
    for (int r = 0; r < ROWS; r++) {
        int l = top_line + r;
        if (l >= nlines) break;
        int n = line_len(l), s = ls[l];
        for (int c = left_col; c < n && c < left_col + COLS; c++) {
            unsigned char ch = (unsigned char)buf[s + c];
            if (ch < 32) ch = ' ';
            gfx_char(cx + TX + (c - left_col) * 8, cy + TY + r * 16, ch, 0x101820, -1);
        }
    }
    gfx_noclip();
    int cc = cur - ls[cl];
    if (cl >= top_line && cl < top_line + ROWS && cc >= left_col && cc <= left_col + COLS)
        gfx_fill(cx + TX + (cc - left_col) * 8, cy + TY + (cl - top_line) * 16, 2, 16, 0x1060D0);
    // scrollbar
    int th = ROWS * 16;
    gfx_fill(cx + NW - 14, cy + TY, 14, th, 0xEEF2F8);
    if (nlines > ROWS) {
        int bh = th * ROWS / nlines; if (bh < 20) bh = 20;
        int by = (th - bh) * top_line / (nlines - ROWS);
        gfx_fill(cx + NW - 12, cy + TY + by, 10, bh, 0xB4C6DE); gfx_rect(cx + NW - 12, cy + TY + by, 10, bh, 0x7F9CC0);
    }
    // prompt
    if (prompt) {
        int py = cy + NH - STATUS_H - 34;
        gfx_fill(cx, py, NW, 34, 0xFFF4C6); gfx_hline(cx, py, NW, 0xD0B25A);
        gfx_text(cx + 10, py + 9, prompt == 1 ? "Open file:" : "Save as:", 0x3A2A00, -1);
        gfx_fill(cx + 100, py + 5, NW - 230, 24, 0xFFFFFF); gfx_rect(cx + 100, py + 5, NW - 230, 24, 0x8C7A3A);
        int vis = (NW - 250) / 8, off = plen > vis ? plen - vis : 0;
        gfx_text(cx + 106, py + 9, pbuf + off, 0x101820, -1);
        gfx_fill(cx + 106 + (plen - off) * 8, py + 9, 2, 16, 0x101820);
        gfx_text(cx + NW - 120, py + 9, "Enter / Esc", 0x6A5A20, -1);
    }
    // status bar
    gfx_gradient_v(cx, cy + NH - STATUS_H, NW, STATUS_H, 0xEEF3FA, 0xD9E3F0);
    gfx_hline(cx, cy + NH - STATUS_H, NW, 0xA9BBD2);
    char st[96]; int n = 0;
    st[n++] = 'L'; st[n++] = 'n'; st[n++] = ' '; n += num(st + n, (unsigned)cl + 1);
    st[n++] = ','; st[n++] = ' '; st[n++] = 'C'; st[n++] = 'o'; st[n++] = 'l'; st[n++] = ' '; n += num(st + n, (unsigned)cc + 1);
    st[n++] = ' '; st[n++] = ' '; n += num(st + n, (unsigned)len); scpy(st + n, " characters", 96 - n); n += slen(st + n);
    gfx_text(cx + 10, cy + NH - STATUS_H + 4, st, 0x203040, -1);
    if (msg[0]) gfx_text(cx + NW - 8 * slen(msg) - 12, cy + NH - STATUS_H + 4, msg, 0x1F5FA0, -1);
}

// ---- input ----
static void finish_prompt(bool ok) {
    int p = prompt; prompt = 0;
    if (!ok || !pbuf[0]) { say(""); return; }
    char full[128]; normalise(pbuf, full);
    if (p == 1) load_file(full); else save_file(full);
}
static bool np_click(GWin* w, int x, int y) {
    (void)w;
    msg[0] = 0;
    if (prompt) return true;
    if (y < TOOL_H) {
        for (int i = 0; i < 4; i++) if (x >= bx[i] && x < bx[i] + bw[i] && y >= 5 && y < 29) {
            if (i == 0) new_file(); else if (i == 1) start_prompt(1); else if (i == 2) do_save(); else start_prompt(2);
        }
        return true;
    }
    if (y >= TY && y < TY + ROWS * 16 && x >= TX && x < NW - 14) {
        int l = top_line + (y - TY) / 16;
        if (l >= nlines) l = nlines - 1;
        int c = (x - TX + 4) / 8 + left_col, ll = line_len(l);
        cur = ls[l] + (c < ll ? c : ll);
        want_col = cur - ls[l];
    }
    return true;
}
static bool np_key(GWin* w, int key) {
    (void)w;
    msg[0] = 0;
    if (prompt) {
        if (key == 27) { finish_prompt(false); return true; }
        if (key == 13 || key == '\n') { finish_prompt(true); return true; }
        if (key == 8) { if (plen > 0) pbuf[--plen] = 0; return true; }
        if (key >= 32 && key < 127 && plen < 96) { pbuf[plen++] = (char)key; pbuf[plen] = 0; }
        return true;
    }
    if (key == 13 || key == '\n') insert_char('\n');
    else if (key == 9) { for (int i = 0; i < 4; i++) insert_char(' '); }
    else if (key >= 32 && key < 127) insert_char((char)key);
    else if (key == 8) delete_back();
    else if (key == 16) delete_fwd();
    else if (key == 3) { if (cur > 0) cur--; want_col = cur - ls[line_of(cur)]; }
    else if (key == 4) { if (cur < len) cur++; want_col = cur - ls[line_of(cur)]; }
    else if (key == 1) move_vert(-1);
    else if (key == 2) move_vert(1);
    else if (key == 14) { cur = ls[line_of(cur)]; want_col = 0; }
    else if (key == 15) { int l = line_of(cur); cur = ls[l] + line_len(l); want_col = line_len(l); }
    else if (key == 17) move_vert(-ROWS);
    else if (key == 18) move_vert(ROWS);
    else return false;
    scroll_to_cursor();
    return true;
}
static void np_init(GWin* w) {
    (void)w;
    prompt = 0; msg[0] = 0;
    if (!req[0]) { if (len == 0) new_file(); }              // keep what was there if the window is reopened
    else new_file();
    take_request();
    if (!fat_ok()) say("No data drive: files cannot be saved");
}
// opening a file while the window is already open
static bool np_tick(GWin* w) { (void)w; if (req[0]) { take_request(); return true; } return false; }

extern const GApp gapp_notepad_k;                          // (a const object has internal linkage in C++ unless it is declared extern first)
const GApp gapp_notepad_k = { "Notepad", icon16_notes, NW, NH, np_init, np_draw, np_click, 0, 0, np_key, np_tick, 0 };
