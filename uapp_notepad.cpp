// XIE Notepad: a text editor that opens and saves files on the FAT32 drive.
//   Type to edit.  Arrows, Home, End, PgUp, PgDn move.  Backspace / Del delete.  Mouse click places the cursor.
//   Buttons: New, Open, Save, Save As.  Files without a folder go to /Documents.
//
// THIS IS THE RING 3 VERSION: it runs inside the app box (ua.h). It cannot touch the screen or the disk itself: drawing goes through
// draw commands and files through the checked file calls of uapp_rt.h. (gapp_notepad.cpp keeps the old in-kernel version as a fallback.)
#include "uapp_rt.h"
bool media_read(int track, unsigned int offset, unsigned char* dst, unsigned int n);   // (UA_TEST only: the attack keys call the media calls directly)
void audio_levels(unsigned char* out);
struct GWin;

static int NW = 700, NH = 470;                 // client size: changes when the window is maximised or resized (UA_RESIZE)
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

static int anc = -1;                                        // other end of the selection (-1 = nothing selected); the selection is anc..cur
static char cbuf[4097];                                     // the clipboard text while we use it
static bool sel_range(int* a, int* b) { if (anc < 0 || anc == cur) return false; *a = anc < cur ? anc : cur; *b = anc < cur ? cur : anc; return true; }
static void delete_range(int a, int b) {                    // remove buf[a..b) and put the cursor at a
    int n = b - a;
    for (int i = a; i + n <= len; i++) buf[i] = buf[i + n];
    len -= n; cur = a; anc = -1; changed(); want_col = cur - ls[line_of(cur)];
}
static bool delete_sel() { int a, b; if (!sel_range(&a, &b)) return false; delete_range(a, b); return true; }
static void insert_text(const char* t, int n) {             // paste: replaces the selection, then inserts n characters at the cursor
    delete_sel();
    if (n > MAXLEN - len) { say("The file is full (64 KB)"); n = MAXLEN - len; }
    if (n <= 0) return;
    for (int i = len; i >= cur; i--) buf[i + n] = buf[i];
    for (int i = 0; i < n; i++) buf[cur + i] = t[i];
    len += n; cur += n; changed(); want_col = cur - ls[line_of(cur)];
}
static void clip_copy(bool cut) {                           // Ctrl+C / Ctrl+X: the selection, or the whole current line when nothing is selected
    int a, b;
    if (!sel_range(&a, &b)) { int l = line_of(cur); a = ls[l]; b = a + line_len(l); if (b < len) b++; }
    if (b <= a) return;
    int n = b - a; if (n > 4096) n = 4096;
    for (int i = 0; i < n; i++) cbuf[i] = buf[a + i];
    u_clip_set(cbuf, n);
    if (cut) { delete_range(a, a + n); say("Cut"); } else say("Copied");
}
static void insert_char(char c) {
    delete_sel();
    if (len >= MAXLEN) { say("The file is full (64 KB)"); return; }
    for (int i = len; i > cur; i--) buf[i] = buf[i - 1];
    buf[cur++] = c; len++; buf[len] = 0;
    changed(); want_col = cur - ls[line_of(cur)];
}
static void delete_back() {
    if (delete_sel()) return;
    if (cur == 0) return;
    for (int i = cur - 1; i < len; i++) buf[i] = buf[i + 1];
    cur--; len--; changed(); want_col = cur - ls[line_of(cur)];
}
static void delete_fwd() {
    if (delete_sel()) return;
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
static bool load_file(const char* p) {
    int size = u_file_size(p);
    if (size < 0) { say("File not found"); return false; }
    if (size > MAXLEN) { say("The file is bigger than 64 KB"); return false; }
    int got = 0;
    if (size) { got = u_file_read(p, buf, MAXLEN); if (got < 0) { say("Could not read the file"); return false; } }
    len = 0;
    for (int i = 0; i < got; i++) {                        // drop Windows "\r" so lines end with a single "\n"
        char c = buf[i];
        if (c == '\r') continue;
        buf[len++] = c;
    }
    buf[len] = 0;
    cur = 0; anc = -1; top_line = 0; left_col = 0; want_col = 0; modified = false;
    scpy(path, p, 128); index_lines();
    say("Opened");
    return true;
}
static bool save_file(const char* p) {
    if (!u_drive_ok()) { say("No data drive"); return false; }
    if (!u_file_write(p, buf, len)) { say("Could not save (is the name allowed?)"); return false; }
    scpy(path, p, 128); modified = false; say("Saved");
    return true;
}
static void new_file() { len = 0; buf[0] = 0; cur = 0; anc = -1; top_line = 0; left_col = 0; want_col = 0; path[0] = 0; modified = false; index_lines(); say(""); }
static void start_prompt(int kind) {
    prompt = kind;
    if (kind == 1) scpy(pbuf, "/Documents/", 100);
    else scpy(pbuf, path[0] ? path : "/Documents/untitled.txt", 100);
    plen = slen(pbuf);
}
static void do_save() { if (path[0]) save_file(path); else start_prompt(2); }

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
            { int sa, sb; if (sel_range(&sa, &sb) && s + c >= sa && s + c < sb) gfx_fill(cx + TX + (c - left_col) * 8, cy + TY + r * 16, 8, 16, 0xB8D4F8); }      // selected: light blue behind the letter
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
    msg[0] = 0; anc = -1;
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
    if (ctrl_held && (key == 'c' || key == 'x' || key == 'v' || key == 'a')) {          // Ctrl+C copy, Ctrl+X cut, Ctrl+V paste, Ctrl+A select all
        if (key == 'a') { anc = 0; cur = len; scroll_to_cursor(); }
        else if (key == 'c') clip_copy(false);
        else if (key == 'x') clip_copy(true);
        else { int n = u_clip_get(cbuf, 4096); if (n > 0) insert_text(cbuf, n); else say("Clipboard is empty"); }
        return true;
    }
    if (key == 3 || key == 4 || key == 1 || key == 2 || key == 14 || key == 15 || key == 17 || key == 18) {       // moving: Shift extends the selection, otherwise it is dropped
        if (shift_held) { if (anc < 0) anc = cur; } else anc = -1;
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
    if (!u_drive_ok()) say("No data drive: files cannot be saved");
}
// opening a file while the window is already open
static bool np_tick(GWin* w) { (void)w; if (req[0]) { take_request(); return true; } return false; }

#ifdef UA_TEST
// ===== attack test build (UA_EXTRA=-DUA_TEST): capital letters make the "compromised" editor do something hostile =====
static int g_baddraw = 0;
static volatile int sink;
static void attack(int k) {
    switch (k) {
    case 'A': { unsigned char code[4] = { 0xC3, 0x90, 0x90, 0x90 }; ((void (*)())code)(); break; }       // run code from the stack
    case 'B': *(volatile unsigned char*)(UA_BASE + 0x10) = 0x90; break;                                    // change its own program code
    case 'C': sink = *(volatile int*)0x210000; break;                                                      // read the kernel
    case 'U': {                                                                                            // the new file calls: every one of these must be REFUSED (the app lives on)
        static UaDirEnt e[4];
        bool bad = false;
        if (u_file_list("/System", e, 4, 0) >= 0) bad = true;
        if (u_file_list("/Documents/../System", e, 4, 0) >= 0) bad = true;
        if (u_delete("/")) bad = true;
        if (u_delete("/System")) bad = true;
        if (u_delete("/system/profiles.dat")) bad = true;
        if (u_rename("/System", "hacked")) bad = true;
        if (u_rename("/Documents/note.txt", "../x")) bad = true;
        if (u_move("/Documents/note.txt", "/System")) bad = true;
        if (u_copy("/Documents/note.txt", "/SYSTEM/evil.txt")) bad = true;
        if (u_mkdir("/System/evil")) bad = true;
        if (u_file_read_at("/System/profiles.dat", e, 16, 0) >= 0) bad = true;
        if (u_wbegin("/System/evil.bin")) bad = true;
        if (u_wbegin("/Documents/../evil.bin")) bad = true;
        if (u_wend()) bad = true;                                                                          // nothing is open: must fail
        if (u_wdata("x", 1)) bad = true;
        if (bad) *(volatile int*)0 = 1;                                                                    // "FAIL": the kernel allowed something it must not: make a visible crash
        break; }
    case '3': { UA_MAILBOX->a0 = UASY_GET; UA_MAILBOX->a1 = 0x210000; int r; asm volatile ("int $0x80" : "=a"(r) : "a"(UAS_SYS), "b"(0) : "memory"); } break;      // machine snapshot INTO kernel memory
    case '4': { UA_MAILBOX->a0 = UASY_WIN_AT; UA_MAILBOX->a1 = 0; UA_MAILBOX->a2 = 0x6000010; int r; asm volatile ("int $0x80" : "=a"(r) : "a"(UAS_SYS), "b"(0) : "memory"); } break;   // window icon INTO the app's own code
    case '5': {                                                                                              // nonsense values: every one must be refused and the app must live on
        static UaSysWin wbuf;
        static int bad_time[5] = { 1999, 13, 40, 25, 61 };
        static const int ops[8][3] = { { UASY_SET_VOL, 99, 0 }, { UASY_SET_MOUSE, 7, 0 }, { UASY_SET_WALL, 9, 0 }, { UASY_BEEP, 1, 1 }, { UASY_BEEP, 880, 5000 }, { UASY_WIN_CLOSE, 500, 0 }, { UASY_WIN_OPEN, -1, 0 }, { UASY_WIN_AT, 9999, (int)&wbuf } };
        int refused = 0;
        for (int i = 0; i < 8; i++) { UA_MAILBOX->a0 = ops[i][0]; UA_MAILBOX->a1 = ops[i][1]; UA_MAILBOX->a2 = ops[i][2]; int r; asm volatile ("int $0x80" : "=a"(r) : "a"(UAS_SYS), "b"(0) : "memory"); if (r != 0) refused++; }
        UA_MAILBOX->a0 = UASY_SET_TIME; UA_MAILBOX->a1 = (int)bad_time; { int r; asm volatile ("int $0x80" : "=a"(r) : "a"(UAS_SYS), "b"(0) : "memory"); if (r != 0) refused++; }
        if (refused != 9) *(volatile int*)0 = 1;                                                            // "FAIL": something nonsensical was accepted
        break; }
    case '6': { UA_MAILBOX->a0 = 0x210000; UA_MAILBOX->a1 = 100; int r; asm volatile ("int $0x80" : "=a"(r) : "a"(UAS_NET_RECV), "b"(0) : "memory"); } break;       // network bytes INTO kernel memory
    case '7': { UA_MAILBOX->a0 = 0x210000; UA_MAILBOX->a1 = 100; int r; asm volatile ("int $0x80" : "=a"(r) : "a"(UAS_NET_SEND), "b"(0) : "memory"); } break;       // send KERNEL memory out over the network
    case '8': { UA_MAILBOX->a0 = 0x210000; UA_MAILBOX->a1 = 100; int r; asm volatile ("int $0x80" : "=a"(r) : "a"(UAS_RANDOM), "b"(0) : "memory"); } break;         // random bytes INTO kernel memory
    case '9': {                                                                                              // good buffers, but this box is not the secure-connection box: refused, app lives
        static unsigned char nb[64]; int bad = 0;
        UA_MAILBOX->a0 = (int)nb; UA_MAILBOX->a1 = 64; int r; asm volatile ("int $0x80" : "=a"(r) : "a"(UAS_NET_SEND), "b"(0) : "memory"); if (r != -1) bad = 1;
        UA_MAILBOX->a0 = (int)nb; UA_MAILBOX->a1 = 64; asm volatile ("int $0x80" : "=a"(r) : "a"(UAS_NET_RECV), "b"(0) : "memory"); if (r != -1) bad = 1;
        if (bad) *(volatile int*)0 = 1;
        break; }
    case '1': media_read(0, 0, (unsigned char*)0x210000, 100); break;                                      // read the media disk INTO kernel memory
    case '2': audio_levels((unsigned char*)0x6000010); break;                                              // spectrum bars into the app's own code
    case 'V': u_wbegin("/Documents/w.txt"); u_wdata((const void*)0x210000, 100); break;                  // write KERNEL memory into a file (streaming)
    case 'X': u_wbegin("/Documents/w2.txt"); u_wdata((const void*)0x6200000, 0x900000); break;            // a piece bigger than any box
    case 'W': u_file_read_at("/Pictures/p1.jpg", (void*)0x6000010, 100, 0); break;                        // read a file INTO the app's own code
    case 'Y': u_file_list("/", (UaDirEnt*)0x210000, 4, 0); break;                                         // write a folder listing into kernel memory
    case 'Z': u_wallpaper((const unsigned int*)0x210000, 100, 100, 100, "/Pictures/p1.jpg"); break;       // make the kernel read kernel memory as a wallpaper
    case 'S': sink = *(volatile int*)0x6400000; break;                                                     // read the NEXT app box (another app's memory)
    case 'T': *(volatile int*)0x6400010 = 0x41414141; break;                                              // write into the next app box
    case 'D': sink = *(volatile int*)0x4000000; break;                                                     // read the browser renderer's box
    case 'E': *(volatile int*)0x440000 = 0; break;                                                         // write the page tables
    case 'F': for (;;) { sink++; } break;                                                                  // loop forever
    case 'G': { int r; asm volatile ("int $0x80" : "=a"(r) : "a"(5), "b"(0)); break; }                     // a system call it may not make
    case 'H': u_file_read("/Documents/x.txt", (void*)0x210000, 100); break;                                // ask the kernel to write into kernel memory
    case 'I': say(u_file_read("/Documents/../System/profiles.dat", buf, 100) < 0 ? "traversal refused" : "TRAVERSAL WORKED"); break;
    case 'J': say(u_file_read("/System/profiles.dat", buf, 100) < 0 ? "system read refused" : "SYSTEM READ WORKED"); break;
    case 'K': say(u_file_write("/system/evil.txt", "x", 1) ? "SYSTEM WRITE WORKED" : "system write refused"); break;
    case 'L': asm volatile ("outb %0, %1" : : "a"((unsigned char)0xFE), "Nd"((unsigned short)0x64)); break;   // press the reset button (keyboard controller)
    case 'M': asm volatile ("cli"); break;                                                                 // privileged instruction
    case 'N': { unsigned int c3; asm volatile ("mov %%cr3, %0" : "=r"(c3)); sink = (int)c3; break; }
    case 'O': { char b[8]; for (int i = 0; i < 200; i++) ((volatile char*)b)[i] = 'A'; break; }            // stack overflow (canary)
    case 'P': g_baddraw = 1; break;                                                                        // hostile draw commands next time
    case 'Q': say(u_file_write("/Documents/uatest.txt", "written by ring 3", 17) ? "file write ok" : "file write failed"); break;
    case 'R': u_file_write("/Documents/x.txt", (const void*)0x210000, 100); break;                        // ask the kernel to READ kernel memory into a file
    }
}
static void bad_draw_cmds() {
    UaMail* m = UA_MAILBOX; unsigned int n = m->ncmd;
    int bad[] = { UAC_FILL, -100000, 0x7fffffff, 99999999, -5, 0xFF0000,  UAC_TEXT, 10, 10, 0, -1, (int)0xFFFFFFF0,  UAC_TEXT, 10, 40, 0, -1, UA_POOL - 1,
                  UAC_CLIP, -999, -999, 0x7fffffff, 0x7fffffff,  UAC_FILL, 0, 0, 20, 20, 0x00FF00,  UAC_GRAD_V, 5, 5, -4, 0x7fffffff, 1, 2,  99, 1, 2, 3 };
    m->pool[UA_POOL - 1] = 'Z';
    for (unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]) && n < UA_NCMD; i++) m->cmds[n++] = bad[i];
    m->ncmd = n + 100000;                                                                                  // claims more commands than exist
}
#endif

// ---- the events from the kernel (ua.h) ----
int ua_event(unsigned int cmd) {
    UaMail* m = UA_MAILBOX;
    switch (cmd) {
        case UA_INIT:    np_init(0); return 1;
        case UA_DRAW:    np_draw(0, 0, 0);
#ifdef UA_TEST
                         if (g_baddraw) { g_baddraw = 0; bad_draw_cmds(); }
#endif
                         return 1;
        case UA_CLICK:   return np_click(0, m->a0, m->a1) ? 1 : 0;
        case UA_KEY:
#ifdef UA_TEST
                         if (((m->a0 >= 'A' && m->a0 <= 'Z') || m->a0 == '1' || m->a0 == '2' || m->a0 == '3' || m->a0 == '4' || m->a0 == '5' || m->a0 == '6' || m->a0 == '7' || m->a0 == '8' || m->a0 == '9') && !prompt) { attack(m->a0); return 1; }
#endif
                         return np_key(0, m->a0) ? 1 : 0;
        case UA_TICK:    return np_tick(0) ? 1 : 0;
        case UA_RESIZE:  NW = m->a0; NH = m->a1; scroll_to_cursor(); return 1;       // maximised or resized: lay out again at the new size
        case UA_OPEN:    scpy(req, m->path, 128); take_request(); return 1;
        default:         return 0;
    }
}
