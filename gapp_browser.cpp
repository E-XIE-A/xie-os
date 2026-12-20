// XIE "Web": the browser window. Tabs, address bar with a security indicator, back/forward/reload/home, bookmarks bar,
// find-in-page, history, view-source, scroll bar and status bar.
//
// How the pieces fit:   gapp_browser.cpp (this file: buttons, tabs, keyboard, mouse)
//                       gfx_html.cpp     (HTML + CSS -> things to paint)        gfx_web.cpp (URLs and "get this page")
// Only ONE page is kept in memory (the one you are looking at). A tab remembers its history of addresses and
// loads the page again when you switch to it, so six tabs cost almost nothing.
#pragma GCC optimize("Os")
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"
#include "gfx_web.h"
#include "gfx_html.h"
#include "gfx_fat.h"

static int PW = 900, PH = 600;   // client size: changes when the window is maximised or resized
#define TAB_Y 0                // y of the tab bar
#define TAB_H 26
#define TB_Y 26                // tool bar (buttons + address bar)
#define TB_H 34
#define BM_Y 60                // bookmarks bar
#define BM_H 22
#define FIND_H 26              // the find bar (only when open)
#define STAT_H 20              // status bar at the bottom
#define SB_W 16                // scroll bar width
#define MAX_TABS 6
#define HMAX 12                // history entries per tab
#define NVIS 40                // visited pages remembered (history page + link colours)

struct Tab { bool used; char* hist[HMAX]; int hscroll[HMAX]; int hn, hi; char title[28]; };
struct Vis { char* url; char title[40]; };

static Tab tabs[MAX_TABS];
static int cur = 0;                         // active tab
static HtmlPage* page = 0;                  // the page of the active tab (0 = none / warning / empty)
static const HtmlInfo* info = 0;
static int scroll = 0;                      // pixels scrolled
static int load_rc = 0;                     // result of the last load (0 = fine)
static bool warn_http = false;              // showing the "this is not encrypted" warning instead of a page
static char status[160];                    // status bar text (link under the mouse, messages)
static char addr[512];                      // address bar text
static int alen = 0;
static bool afocus = false, asel = false;   // address bar has the keyboard / its text is selected (typing replaces it)
static bool findopen = false, ffocus = false, secpanel = false;
static char fbuf[32]; static int flen = 0, fcount = 0, fcur = 0;
static int hover = -1;
static bool drag = false; static int drag_dy = 0;
static Vis vis[NVIS]; static int nvis = 0;
static char allow[6][64]; static int nallow = 0;     // sites the user clicked through for plain http (until the window closes)
static WebBm bm[WEB_MAX_BM]; static int nbm = 0;
static bool started = false;

// ---------------------------------------------------------------- small helpers
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scpy(char* d, const char* s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static bool seq(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
static bool sstart(const char* s, const char* p) { while (*p) { if (*s != *p) return false; s++; p++; } return true; }
// Writes number v after position o in out and returns the new length.
static int putnum(char* out, int o, int v) { char t[12]; int n = 0; if (v <= 0) { out[o++] = '0'; return o; } while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } while (n) out[o++] = t[--n]; return o; }
static int vh() { return PH - (TB_Y + TB_H + BM_H) - STAT_H - (findopen ? FIND_H : 0); }       // height of the page area
static int vtop() { return TB_Y + TB_H + BM_H + (findopen ? FIND_H : 0); }                       // y of the page area
static int max_scroll() { int c = info ? info->height : 0; int m = c - vh(); return m < 0 ? 0 : m; }
static void clamp_scroll() { int m = max_scroll(); if (scroll > m) scroll = m; if (scroll < 0) scroll = 0; }
static void say(const char* t) { scpy(status, t, sizeof(status)); }

// ---------------------------------------------------------------- history and visited pages
// Has this address been visited (so its links get the "visited" colour)?
static bool visited_cb(const char* url) { for (int i = 0; i < nvis; i++) if (seq(vis[i].url, url)) return true; return false; }
// Remembers a visited page (the oldest is forgotten when the list is full).
static void remember(const char* url, const char* title) {
    for (int i = 0; i < nvis; i++) if (seq(vis[i].url, url)) { scpy(vis[i].title, title, 40); return; }
    if (nvis == NVIS) { web_free(vis[0].url); for (int i = 1; i < NVIS; i++) vis[i - 1] = vis[i]; nvis--; }
    char* u = (char*)web_alloc((unsigned)slen(url) + 1);
    if (!u) return;
    scpy(u, url, slen(url) + 1);
    vis[nvis].url = u; scpy(vis[nvis].title, title, 40); nvis++;
}
// Builds the about:history page (newest first) as HTML.
static unsigned char* history_page(unsigned int* len) {
    WebBuf b;
    if (!wb_init(&b, 16 * 1024)) return 0;
    wb_add(&b, "<html><head><title>History</title><style>body{background-color:#e8f0fa;color:#1b3552}h1{color:#1f5fa8;font-size:32px}a{color:#1f5fa8}</style></head><body><h1>History</h1>");
    if (nvis == 0) wb_add(&b, "<p>No pages visited yet.</p>");
    wb_add(&b, "<ul>");
    for (int i = nvis - 1; i >= 0; i--) { wb_add(&b, "<li><a href=\""); wb_esc(&b, vis[i].url); wb_add(&b, "\">"); wb_esc(&b, vis[i].title[0] ? vis[i].title : vis[i].url); wb_add(&b, "</a> <small>"); wb_esc(&b, vis[i].url); wb_add(&b, "</small>"); }
    wb_add(&b, "</ul><p>History is kept in memory only: it is gone when you close the Web window.</p></body></html>");
    *len = b.n;
    return (unsigned char*)b.p;
}

// ---------------------------------------------------------------- loading pages
// Is plain http allowed for this host (the user clicked "Continue" before)?
static bool http_ok(const char* host) { for (int i = 0; i < nallow; i++) if (seq(allow[i], host)) return true; return false; }
// Gets the host of an http URL into host (for the warning page).
static void host_of(const char* url, char* host) { WebUrl u; host[0] = 0; if (web_parse_url(url, &u)) scpy(host, u.host, 64); }

// Throws the current page away.
static void drop_page() { if (page) html_free(page); page = 0; info = 0; hover = -1; findopen = ffocus = false; fcount = 0; }

// Loads the address of the active tab's current history entry and shows it.
// ---- downloads: a page that is not for showing (a zip, a pdf, a song ...) is saved into /Downloads and a small page says so ----
static bool is_download_mime(const char* m) {
    if (sstart(m, "application/xhtml") || sstart(m, "application/xml")) return false;
    return sstart(m, "application/") || sstart(m, "audio/") || sstart(m, "video/") || sstart(m, "font/");
}
static void put_num(char* d, unsigned v, int n) {          // appends the number v (no 64-bit maths) to the text d
    char t[12]; int k = 0; if (!v) t[k++] = '0'; while (v) { t[k++] = (char)('0' + v % 10); v /= 10; }
    int l = slen(d); while (k && l < n - 1) d[l++] = t[--k]; d[l] = 0;
}
static void put_str(char* d, const char* s, int n) { int l = slen(d); scpy(d + l, s, n - l); }
// Saves the bytes under a safe name taken from the address. Returns a page (web_alloc memory) telling what happened.
static unsigned char* save_download(const char* url, const unsigned char* d, unsigned int len, unsigned int* outlen) {
    char name[40]; int n = 0;
    const char* p = url; for (const char* q = url; *q && *q != '?' && *q != '#'; q++) if (*q == '/') p = q + 1;     // after the last "/"
    for (; *p && *p != '?' && *p != '#' && n < 31; p++) { char ch = *p; if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '.' || ch == '-' || ch == '_') name[n++] = ch; }
    name[n] = 0;
    if (n == 0 || name[0] == '.') scpy(name, "download.bin", 40);
    char note[160]; note[0] = 0; bool ok = false;
    if (!fat_ok()) scpy(note, "There is no data drive, so nothing could be saved.", 160);
    else {
        FatEntry t; unsigned int dir = 0; bool have = fat_resolve("/Downloads", &t) && (t.attr & FAT_DIR);
        if (have) dir = t.cluster; else have = fat_mkdir(fat_root(), "Downloads", &dir);
        if (have) {
            char nm[48]; scpy(nm, name, 40);
            for (int k = 1; k < 20 && fat_find(dir, nm, &t); k++) { nm[0] = 0; put_num(nm, (unsigned)k, 8); put_str(nm, "-", 8); put_str(nm, name, 48); }    // name taken: 1-name, 2-name ...
            FatWriter w;
            ok = fat_wopen(dir, nm, &w) && fat_wwrite(&w, d, len);
            if (ok) ok = fat_wclose(&w);
            if (ok) { scpy(note, "Saved as /Downloads/", 160); put_str(note, nm, 160); }
        }
        if (!ok && !note[0]) scpy(note, "Could not save it (the drive may be full).", 160);
    }
    char* out = (char*)web_alloc(600);
    if (!out) return 0;
    out[0] = 0;
    put_str(out, "<html><head><title>Download</title></head><body><h2>", 600); put_str(out, ok ? "Download saved" : "Download failed", 600);
    put_str(out, "</h2><p>", 600); put_str(out, note, 600); put_str(out, "</p><p>Size: ", 600); put_num(out, len, 600);
    put_str(out, " bytes.</p><p>Web never runs what it downloads. Find it in the Files app, in the Downloads place.</p></body></html>", 600);
    *outlen = (unsigned)slen(out);
    return (unsigned char*)out;
}
static void show_current(int newscroll) {
    Tab* t = &tabs[cur];
    drop_page(); warn_http = false; load_rc = 0; scroll = newscroll; secpanel = false; status[0] = 0;
    const char* url = t->hist[t->hi];
    scpy(addr, url, sizeof(addr)); alen = slen(addr); afocus = false; asel = false;
    bool vsrc = sstart(url, "view-source:");
    const char* real = vsrc ? url + 12 : url;
    if (sstart(real, "http:") ) {                                              // plain http: warning first
        char host[64]; host_of(real, host);
        if (!http_ok(host)) { warn_http = true; scpy(t->title, "Not encrypted", 28); return; }
    }
    unsigned char* data = 0; unsigned int len = 0; char mime[48];
    if (!vsrc && seq(real, "about:history")) { data = history_page(&len); scpy(mime, "text/html", 48); load_rc = 0; }
    else load_rc = web_fetch(real, &data, &len, mime, sizeof(mime));
    if (!data) { scpy(t->title, "Error", 28); load_rc = WEB_E_MEM; return; }
    if (vsrc) scpy(mime, "text/plain", 48);
    if (!vsrc && load_rc == 0 && seq(mime, "application/json")) scpy(mime, "text/plain", 48);            // data pages are shown as plain text
    else if (!vsrc && load_rc == 0 && is_download_mime(mime)) {
        unsigned int plen2 = 0; unsigned char* pg = save_download(real, data, len, &plen2);
        web_free(data); data = pg; len = plen2; scpy(mime, "text/html", 48);
        if (!data) { scpy(t->title, "Out of memory", 28); load_rc = WEB_E_MEM; return; }
    }
    page = html_load(url, data, len, mime);
    web_free(data);
    if (!page) { scpy(t->title, "Out of memory", 28); load_rc = WEB_E_MEM; return; }
    info = html_info(page);
    scpy(t->title, info->title, 28);
    if (load_rc == 0 && !sstart(real, "about:blank")) remember(url, info->title);
    clamp_scroll();
}
// Goes to a new address in the active tab (adds a history entry). Forward entries are dropped.
static void go(const char* url) {
    Tab* t = &tabs[cur];
    if (t->hn > 0) t->hscroll[t->hi] = scroll;
    for (int i = t->hi + 1; i < t->hn; i++) { web_free(t->hist[i]); t->hist[i] = 0; }
    t->hn = t->hi + 1 > t->hn ? t->hn : t->hi + 1;
    if (t->hn == HMAX) { web_free(t->hist[0]); for (int i = 1; i < HMAX; i++) { t->hist[i - 1] = t->hist[i]; t->hscroll[i - 1] = t->hscroll[i]; } t->hn--; }
    char* u = (char*)web_alloc((unsigned)slen(url) + 1);
    if (!u) { say("Out of memory"); return; }
    scpy(u, url, slen(url) + 1);
    t->hist[t->hn] = u; t->hscroll[t->hn] = 0; t->hi = t->hn; t->hn++;
    show_current(0);
}
// Moves back (d = -1) or forward (d = +1) in the history of the active tab.
static void step(int d) {
    Tab* t = &tabs[cur];
    int ni = t->hi + d;
    if (ni < 0 || ni >= t->hn) return;
    t->hscroll[t->hi] = scroll; t->hi = ni;
    show_current(t->hscroll[ni]);
}
// Takes what the user typed and opens it (adds https:// when needed, "view-source:" in front is understood).
static void go_typed(const char* typed) {
    char out[WEB_MAX_URL + 16];
    while (*typed == ' ') typed++;
    if (sstart(typed, "view-source:")) {
        char inner[WEB_MAX_URL + 8]; web_normalize_input(typed + 12, inner, sizeof(inner));
        scpy(out, "view-source:", 16); scpy(out + 12, inner, (int)sizeof(out) - 12); go(out); return;
    }
    web_normalize_input(typed, out, sizeof(out));
    go(out);
}
// Opens a new tab showing the start page.
static void new_tab() {
    for (int i = 0; i < MAX_TABS; i++) if (!tabs[i].used) {
        if (tabs[cur].hn > 0) tabs[cur].hscroll[tabs[cur].hi] = scroll;
        Tab* t = &tabs[i]; t->used = true; t->hn = t->hi = 0; t->title[0] = 0; cur = i;
        go("about:home"); return;
    }
    say("Six tabs is the limit: close one first");
}
// Frees everything a tab holds.
static void free_tab(int i) { Tab* t = &tabs[i]; for (int k = 0; k < t->hn; k++) { web_free(t->hist[k]); t->hist[k] = 0; } t->hn = t->hi = 0; t->used = false; }
// Switches to tab i.
static void select_tab(int i) {
    if (i == cur || !tabs[i].used) return;
    if (tabs[cur].hn > 0) tabs[cur].hscroll[tabs[cur].hi] = scroll;
    cur = i; show_current(tabs[i].hscroll[tabs[i].hi]);
}
// Closes tab i (the last tab closing leaves a fresh start page).
static void close_tab(int i) {
    int n = 0; for (int k = 0; k < MAX_TABS; k++) if (tabs[k].used) n++;
    free_tab(i);
    if (n <= 1) { tabs[i].used = true; cur = i; go("about:home"); return; }
    if (i == cur) { int k = i; do { k = (k + MAX_TABS - 1) % MAX_TABS; } while (!tabs[k].used); cur = k; show_current(tabs[k].hscroll[tabs[k].hi]); }
}

// ---------------------------------------------------------------- bookmarks
static int bm_find(const char* url) { for (int i = 0; i < nbm; i++) if (seq(bm[i].url, url)) return i; return -1; }
// Adds the current page to the bookmarks, or removes it when it is already there. Saved to /System/bookmarks.txt.
static void toggle_bookmark() {
    const char* url = tabs[cur].hist[tabs[cur].hi]; if (!url) return;
    int k = bm_find(url);
    if (k >= 0) { for (int i = k + 1; i < nbm; i++) bm[i - 1] = bm[i]; nbm--; say("Bookmark removed"); }
    else {
        if (nbm >= WEB_MAX_BM || slen(url) > 127 || sstart(url, "view-source:")) { say("Cannot bookmark this page (list full or address too long)"); return; }
        scpy(bm[nbm].url, url, 128); scpy(bm[nbm].title, tabs[cur].title[0] ? tabs[cur].title : url, 28); nbm++; say("Bookmark added");
    }
    web_bm_save(bm, nbm);
}

// ---------------------------------------------------------------- find in page
// The find text changed: count the matches and jump to the first.
static void find_changed() {
    if (!page) return;
    fbuf[flen] = 0; fcount = html_find_set(page, fbuf); fcur = 0;
    if (fcount) { int y = html_find_go(page, 0); if (y >= 0) { scroll = y - 40; clamp_scroll(); } }
}
// Next (d = 1) or previous (d = -1) match.
static void find_step(int d) {
    if (!page || !fcount) return;
    fcur = (fcur + d + fcount) % fcount;
    int y = html_find_go(page, fcur); if (y >= 0) { scroll = y - 40; clamp_scroll(); }
}
static void find_toggle(bool on) {
    findopen = on; ffocus = on; afocus = false;
    if (!on && page) html_find_set(page, "");
    if (on) { flen = 0; fbuf[0] = 0; fcount = 0; }
    clamp_scroll();
}

// ---------------------------------------------------------------- drawing
static unsigned int mixc(unsigned int a, unsigned int b, int t) { return gfx_mix(a, b, t); }
// A push button with a text label.
static void btn(int x, int y, int w, int h, const char* t, bool on) {
    gfx_gradient_v(x, y, w, h, on ? 0xFDFEFF : 0xF0F2F5, on ? 0xD6E2F2 : 0xE0E4EA); gfx_rect(x, y, w, h, on ? 0x7F97B8 : 0xB4BCC8);
    gfx_text(x + (w - gfx_text_width(t)) / 2, y + (h - 16) / 2, t, on ? 0x14202E : 0x8A94A0, -1);
}
// The padlock / warning sign in the address bar. Green closed = https, grey = local or built-in, red open = not encrypted, red cross = failed.
static void lock_icon(int x, int y, int kind) {
    unsigned int c = kind == 1 ? 0x1E8A2E : kind == 2 ? 0xC02020 : kind == 3 ? 0xC02020 : 0x607080;
    gfx_fill(x + 1, y + 6, 12, 9, c);                                            // the body
    gfx_rect(x + 3, y + 1, 8, 8, c); gfx_fill(x + 4, y + 2, 6, 3, 0xFFFFFF);     // the shackle
    if (kind == 2) gfx_fill(x + 9, y + 1, 5, 4, 0xFFFFFF);                       // open shackle
    if (kind == 1) gfx_fill(x + 6, y + 9, 2, 3, 0xFFFFFF);
    if (kind == 3) { gfx_char(x + 3, y - 1, 'X', 0xFFFFFF, -1); }
    if (kind == 0) gfx_char(x + 3, y - 1, 'i', 0xFFFFFF, -1);
}
// 0 local/built-in, 1 https, 2 http (not encrypted), 3 failed
static int sec_kind() {
    const char* u = tabs[cur].hist[tabs[cur].hi]; if (!u) return 0;
    if (sstart(u, "view-source:")) u += 12;
    if (warn_http || (load_rc != 0)) return 3;
    return sstart(u, "https:") ? 1 : sstart(u, "http:") ? 2 : 0;
}
// Draws the address text: scheme in colour, the host name in dark bold, the rest in grey (so the real site is easy to see).
static void draw_addr(int x, int y, int maxc) {
    int hs = 0, he = 0, n = alen;
    const char* p = addr; int q = 0;
    if (sstart(p, "view-source:")) q = 12;
    int sc = 0; while (p[q + sc] && p[q + sc] != ':') sc++;
    if (p[q + sc] == ':' && p[q + sc + 1] == '/' && p[q + sc + 2] == '/') { hs = q + sc + 3; he = hs; while (p[he] && p[he] != '/' && p[he] != '?' && p[he] != '#') he++; }
    bool https = sstart(p + q, "https:"), http = sstart(p + q, "http:");
    for (int i = 0; i < n && i < maxc; i++) {
        unsigned int c = 0x707880;
        if (i >= hs && i < he) c = 0x000000; else if (i < hs && (https || http)) c = https ? 0x1E7A2E : 0xB02020;
        gfx_char(x + i * 8, y, (unsigned char)addr[i], c, -1);
        if (i >= hs && i < he) gfx_char(x + i * 8 + 1, y, (unsigned char)addr[i], c, -1);
    }
}
// The "this page is not encrypted" warning, drawn by the browser itself (a web page can never fake or click it).
static void draw_warn(int x, int y, int w, int h) {
    gfx_fill(x, y, w, h, 0xFBEDEA);
    int bx = x + 80, by = y + 50, bw = w - 160, bh = 250;
    gfx_fill(bx, by, bw, bh, 0xFFFFFF); gfx_rect(bx, by, bw, bh, 0xB02020); gfx_fill(bx, by, bw, 34, 0xB02020);
    gfx_text_bold(bx + 14, by + 9, "Warning: this connection is not encrypted", 0xFFFFFF, -1);
    char host[64]; const char* u = tabs[cur].hist[tabs[cur].hi]; host_of(u + (sstart(u, "view-source:") ? 12 : 0), host);
    gfx_text(bx + 14, by + 50, "You are about to open a plain http:// page from", 0x302020, -1);
    gfx_text_bold(bx + 14, by + 72, host, 0x000000, -1);
    gfx_text(bx + 14, by + 100, "Anyone on the network can read or change what you", 0x302020, -1);
    gfx_text(bx + 14, by + 118, "see and send. Web only opens https:// pages by", 0x302020, -1);
    gfx_text(bx + 14, by + 136, "default. If you choose to go on, this site is allowed", 0x302020, -1);
    gfx_text(bx + 14, by + 154, "until you close the Web window.", 0x302020, -1);
    btn(bx + 14, by + bh - 50, 170, 30, "Go back to safety", true);
    gfx_gradient_v(bx + bw - 214, by + bh - 50, 200, 30, 0xFFE4E0, 0xF2B8B0); gfx_rect(bx + bw - 214, by + bh - 50, 200, 30, 0xB02020);
    gfx_text(bx + bw - 214 + 12, by + bh - 50 + 7, "Continue (not safe)", 0x601010, -1);
}
// The little panel that opens when you click the padlock: what Web did with this page.
static void draw_secpanel(int x, int y) {
    int k = sec_kind(); char t[96]; int n;
    gfx_fill(x, y, 400, 130, 0xFFFFFF); gfx_rect(x, y, 400, 130, 0x7F97B8);
    const char* l1 = k == 1 ? "Secure connection (https)" : k == 2 ? "NOT encrypted (http)" : k == 3 ? "This page could not be loaded safely" : "Local or built-in page: nothing was sent over a network";
    gfx_text_bold(x + 10, y + 8, l1, k == 1 ? 0x1E7A2E : k == 0 ? 0x304050 : 0xB02020, -1);
    int sc = info ? info->nscripts : 0, ob = info ? info->nblocked : 0;
    n = putnum(t, 0, sc); scpy(t + n, sc == 1 ? " script blocked, " : " scripts blocked, ", 40); n += slen(t + n); n = putnum(t, n, ob); scpy(t + n, " other items blocked", 40);
    gfx_text(x + 10, y + 32, t, 0x203040, -1);
    n = putnum(t, 0, info ? info->nforms : 0); scpy(t + n, " forms (read-only), ", 30); n += slen(t + n); n = putnum(t, n, info ? info->nimages : 0); scpy(t + n, " pictures. Cookies: none, ever.", 40);
    gfx_text(x + 10, y + 50, t, 0x203040, -1);
    n = putnum(t, 0, (int)(web_mem_used() / 1024)); scpy(t + n, " KB of browser memory in use", 40);
    gfx_text(x + 10, y + 68, info && info->truncated ? info->note : t, info && info->truncated ? 0xB05000 : 0x203040, -1);
    WebUrl u; const char* cu = tabs[cur].hist[tabs[cur].hi];
    if (cu && web_parse_url(cu + (sstart(cu, "view-source:") ? 12 : 0), &u) && u.punycode) gfx_text(x + 10, y + 86, "Address has xn-- (punycode): shown raw, as typed", 0xB05000, -1);
    gfx_text(x + 10, y + 108, "Full details: type about:security", 0x607080, -1);
}
// Paints the whole window.
static void b_draw(GWin* w, int cx, int cy) {
    (void)w;
    if (!started) return;
    gfx_fill(cx, cy, PW, PH, 0xF4F8FD);
    // tab bar
    gfx_gradient_v(cx, cy + TAB_Y, PW, TAB_H, 0xC9D8EC, 0xB4C6DE);
    int tx = 4;
    for (int i = 0; i < MAX_TABS; i++) if (tabs[i].used) {
        bool a = i == cur;
        gfx_gradient_v(cx + tx, cy + 3, 146, TAB_H - 3, a ? 0xFFFFFF : 0xE4ECF6, a ? 0xF4F8FD : 0xCCD9EA); gfx_rect(cx + tx, cy + 3, 146, TAB_H - 3, 0x8CA2BD);
        char t[20]; scpy(t, tabs[i].title[0] ? tabs[i].title : "New tab", 16);
        gfx_text(cx + tx + 6, cy + 7, t, a ? 0x102030 : 0x405060, -1);
        gfx_text(cx + tx + 146 - 16, cy + 7, "x", 0x704040, -1);
        tx += 150;
    }
    int nt = 0; for (int i = 0; i < MAX_TABS; i++) if (tabs[i].used) nt++;
    if (nt < MAX_TABS) btn(cx + tx, cy + 4, 24, TAB_H - 5, "+", true);
    // tool bar
    gfx_gradient_v(cx, cy + TB_Y, PW, TB_H, 0xF4F8FD, 0xDCE6F2); gfx_hline(cx, cy + TB_Y + TB_H - 1, PW, 0xA9BBD2);
    Tab* t = &tabs[cur];
    btn(cx + 6, cy + TB_Y + 5, 28, 24, "<", t->hi > 0); btn(cx + 38, cy + TB_Y + 5, 28, 24, ">", t->hi + 1 < t->hn);
    btn(cx + 70, cy + TB_Y + 5, 56, 24, "Reload", true); btn(cx + 130, cy + TB_Y + 5, 48, 24, "Home", true);
    int ax = cx + 184, aw = PW - 184 - 6 - 24 - 6 - 48 - 4 - 56 - 6;
    gfx_fill(ax, cy + TB_Y + 5, aw, 24, 0xFFFFFF); gfx_rect(ax, cy + TB_Y + 5, aw, 24, afocus ? 0x3D7FD0 : 0x7F97B8);
    lock_icon(ax + 6, cy + TB_Y + 9, sec_kind());
    int maxc = (aw - 56) / 8;
    if (afocus) {
        int off = alen > maxc ? alen - maxc : 0;
        if (asel) gfx_fill(ax + 28, cy + TB_Y + 8, (alen - off) * 8 + 2, 18, 0xB8D4F8);
        for (int i = off; i < alen; i++) gfx_char(ax + 30 + (i - off) * 8, cy + TB_Y + 9, (unsigned char)addr[i], 0x000000, -1);
        if (!asel) gfx_vline(ax + 30 + (alen - off) * 8, cy + TB_Y + 8, 17, 0x000000);
    } else draw_addr(ax + 30, cy + TB_Y + 9, maxc);
    bool bmk = bm_find(t->hist[t->hi] ? t->hist[t->hi] : "") >= 0;
    gfx_char(ax + aw - 20, cy + TB_Y + 9, bmk ? 0x0F : 0x09, bmk ? 0xE8A000 : 0x8090A0, -1);                // the bookmark star (sun symbol / ring)
    btn(cx + PW - 6 - 56 - 4 - 48 - 6 + 2, cy + TB_Y + 5, 48, 24, "Find", true); btn(cx + PW - 6 - 56, cy + TB_Y + 5, 56, 24, "Source", page != 0);
    // bookmarks bar
    gfx_fill(cx, cy + BM_Y, PW, BM_H, 0xE6EEF8); gfx_hline(cx, cy + BM_Y + BM_H - 1, PW, 0xC0CEE0);
    int bx = 6;
    for (int i = 0; i < nbm; i++) { int bw = slen(bm[i].title) * 8 + 16; if (bx + bw > PW) break; gfx_text(cx + bx + 8, cy + BM_Y + 3, bm[i].title, 0x1B3F6B, -1); bx += bw; gfx_vline(cx + bx - 2, cy + BM_Y + 4, 14, 0xC0CEE0); }
    // find bar
    if (findopen) {
        int fy = cy + BM_Y + BM_H;
        gfx_fill(cx, fy, PW, FIND_H, 0xDDE8F6); gfx_hline(cx, fy + FIND_H - 1, PW, 0xA9BBD2);
        gfx_text(cx + 8, fy + 5, "Find:", 0x203040, -1);
        gfx_fill(cx + 56, fy + 2, 220, 22, 0xFFFFFF); gfx_rect(cx + 56, fy + 2, 220, 22, ffocus ? 0x3D7FD0 : 0x7F97B8);
        gfx_text(cx + 62, fy + 5, fbuf, 0x000000, -1); if (ffocus) gfx_vline(cx + 62 + flen * 8, fy + 4, 17, 0);
        btn(cx + 284, fy + 2, 56, 22, "Next", true); btn(cx + 344, fy + 2, 56, 22, "Prev", true); btn(cx + 404, fy + 2, 24, 22, "x", true);
        char m[40]; int n = 0;
        if (flen) { n = putnum(m, 0, fcount ? fcur + 1 : 0); m[n++] = '/'; n = putnum(m, n, fcount); scpy(m + n, " matches", 12); gfx_text(cx + 438, fy + 5, m, fcount ? 0x203040 : 0xB02020, -1); }
    }
    // page area
    int py = cy + vtop(), ph = vh();
    if (warn_http) draw_warn(cx, py, PW, ph + 0);
    else if (page) {
        html_draw(page, cx, py, PW - SB_W, ph, scroll);
        // scroll bar
        int sx = cx + PW - SB_W;
        gfx_fill(sx, py, SB_W, ph, 0xE8EDF4);
        btn(sx, py, SB_W, SB_W, "", true); gfx_char(sx + 4, py - 1, 0x18, 0x203040, -1);
        btn(sx, py + ph - SB_W, SB_W, SB_W, "", true); gfx_char(sx + 4, py + ph - SB_W - 1, 0x19, 0x203040, -1);
        int ms = max_scroll(), trk = ph - 2 * SB_W;
        if (ms > 0 && trk > 8) {
            int th = trk * ph / (info->height); if (th < 24) th = 24; if (th > trk) th = trk;
            int ty = py + SB_W + (trk - th) * scroll / ms;
            gfx_gradient_h(sx + 1, ty, SB_W - 2, th, 0xF4F8FD, 0xB8C8DE); gfx_rect(sx + 1, ty, SB_W - 2, th, 0x7F97B8);
        }
    } else gfx_fill(cx, py, PW, ph, 0xFFFFFF);
    // status bar
    int sy = cy + PH - STAT_H;
    gfx_gradient_v(cx, sy, PW, STAT_H, 0xEEF3FA, 0xD8E2F0); gfx_hline(cx, sy, PW, 0xA9BBD2);
    gfx_text(cx + 6, sy + 2, status, 0x203040, -1);
    if (info) {
        char s[64]; int n = putnum(s, 0, info->nscripts); scpy(s + n, info->nscripts == 1 ? " script blocked" : " scripts blocked", 20);
        gfx_text(cx + PW - 8 - gfx_text_width(s), sy + 2, s, info->nscripts ? 0xB05000 : 0x507050, -1);
    }
    if (secpanel) draw_secpanel(cx + 184, cy + TB_Y + TB_H - 2);
}

// ---------------------------------------------------------------- mouse
// Which tab is under x (in the tab bar)? -1 none, 100+i = the close box of tab i, 200 = the + button.
static int tab_at(int x) {
    int tx = 4;
    for (int i = 0; i < MAX_TABS; i++) if (tabs[i].used) { if (x >= tx && x < tx + 146) return x >= tx + 146 - 22 ? 100 + i : i; tx += 150; }
    return (x >= tx && x < tx + 24) ? 200 : -1;
}
// Moves the page so the scroll thumb follows the mouse (y is relative to the window client).
static void drag_to(int y) {
    int ph = vh(), trk = ph - 2 * SB_W, ms = max_scroll();
    if (ms <= 0 || trk <= 8) return;
    int th = trk * ph / info->height; if (th < 24) th = 24;
    int span = trk - th; if (span < 1) span = 1;
    int ty = y - vtop() - SB_W - drag_dy;
    scroll = ty * ms / span; clamp_scroll();
}
static bool b_click(GWin* w, int x, int y) {
    (void)w;
    if (!started) return false;
    bool had_panel = secpanel; secpanel = false;
    if (y < TAB_H) {
        int h = tab_at(x);
        if (h >= 200) new_tab(); else if (h >= 100) close_tab(h - 100); else if (h >= 0) select_tab(h);
        return true;
    }
    if (y < TB_Y + TB_H) {
        Tab* t = &tabs[cur];
        int ax = 184, aw = PW - 184 - 6 - 24 - 6 - 48 - 4 - 56 - 6;
        if (x >= 6 && x < 34) step(-1);
        else if (x >= 38 && x < 66) step(1);
        else if (x >= 70 && x < 126) { if (t->hn) show_current(scroll); }
        else if (x >= 130 && x < 178) go("about:home");
        else if (x >= ax && x < ax + 28) { if (!had_panel) secpanel = true; }
        else if (x >= ax + aw - 26 && x < ax + aw) toggle_bookmark();
        else if (x >= ax && x < ax + aw) { afocus = true; asel = true; ffocus = false; }
        else if (x >= PW - 6 - 56 - 4 - 48 - 6 + 2 && x < PW - 6 - 56 - 4) find_toggle(!findopen);
        else if (x >= PW - 6 - 56 && x < PW - 6) { if (page && t->hist[t->hi] && !sstart(t->hist[t->hi], "view-source:") && !sstart(t->hist[t->hi], "about:")) { char u[WEB_MAX_URL + 16]; scpy(u, "view-source:", 16); scpy(u + 12, t->hist[t->hi], (int)sizeof(u) - 12); go(u); } }
        else afocus = false;
        return true;
    }
    if (y < BM_Y + BM_H) {
        int bx = 6;
        for (int i = 0; i < nbm; i++) { int bw = slen(bm[i].title) * 8 + 16; if (bx + bw > PW) break; if (x >= bx && x < bx + bw) { go(bm[i].url); return true; } bx += bw; }
        afocus = false; return true;
    }
    int ph = vh(), top = vtop();
    if (findopen && y < top) {
        int fy = BM_Y + BM_H;
        if (x >= 56 && x < 276) ffocus = true;
        else if (x >= 284 && x < 340) find_step(1);
        else if (x >= 344 && x < 400) find_step(-1);
        else if (x >= 404 && x < 428) find_toggle(false);
        (void)fy; return true;
    }
    afocus = false; ffocus = false;
    if (y >= top + ph) return true;
    if (warn_http) {
        int bx = 80, by = top + 50, bw = PW - 160, bh = 250;
        if (y >= by + bh - 50 && y < by + bh - 20) {
            if (x >= bx + 14 && x < bx + 184) { if (tabs[cur].hi > 0) step(-1); else go("about:home"); }
            else if (x >= bx + bw - 214 && x < bx + bw - 14) {
                const char* u = tabs[cur].hist[tabs[cur].hi]; char host[64]; host_of(u + (sstart(u, "view-source:") ? 12 : 0), host);
                if (nallow < 6) scpy(allow[nallow++], host, 64);
                show_current(0);
            }
        }
        return true;
    }
    if (!page) return true;
    if (x >= PW - SB_W) {                                                      // scroll bar
        int ms = max_scroll(), trk = ph - 2 * SB_W; int ry = y - top;
        if (ry < SB_W) { scroll -= 48; clamp_scroll(); }
        else if (ry >= ph - SB_W) { scroll += 48; clamp_scroll(); }
        else if (ms > 0 && trk > 8) {
            int th = trk * ph / info->height; if (th < 24) th = 24;
            int ty = SB_W + (trk - th) * scroll / ms;
            if (ry >= ty && ry < ty + th) { drag = true; drag_dy = ry - ty; }
            else { scroll += ry < ty ? -(ph - 40) : (ph - 40); clamp_scroll(); }
        }
        return true;
    }
    int l = html_link_at(page, x, y - top + scroll);
    if (l >= 0) {
        const char* u = html_link_url(page, l); const char* from = tabs[cur].hist[tabs[cur].hi];
        if (u && from) {
            if (!web_nav_allowed(from, u)) say("Blocked: a web page may not open file: or about: pages");
            else go(u);
        }
    }
    return true;
}
static bool b_move(GWin* w, int x, int y, bool left_down) {
    (void)w;
    if (!started) return false;
    if (drag) { if (!left_down) { drag = false; return false; } int o = scroll; drag_to(y); return o != scroll; }
    int top = vtop();
    if (!page || x < 0 || x >= PW - SB_W || y < top || y >= top + vh()) { if (hover >= 0) { hover = -1; status[0] = 0; return true; } return false; }
    int l = html_link_at(page, x, y - top + scroll);
    if (l == hover) return false;
    hover = l;
    if (l >= 0) { const char* u = html_link_url(page, l); say(u ? u : ""); } else status[0] = 0;
    return true;
}
static bool b_release(GWin* w, int x, int y) { (void)w; (void)x; (void)y; bool d = drag; drag = false; return d; }

// ---------------------------------------------------------------- keyboard
static bool b_key(GWin* w, int k) {
    (void)w;
    if (!started) return false;
    if (afocus) {
        if (k == 13 || k == 10) { addr[alen] = 0; afocus = false; go_typed(addr); return true; }
        if (k == 27) { afocus = false; asel = false; const char* u = tabs[cur].hist[tabs[cur].hi]; if (u) { scpy(addr, u, sizeof(addr)); alen = slen(addr); } return true; }
        if (k == 8) { if (asel) { alen = 0; asel = false; } else if (alen > 0) alen--; addr[alen] = 0; return true; }
        if (k >= 32 && k < 127) { if (asel) { alen = 0; asel = false; } if (alen < (int)sizeof(addr) - 1) { addr[alen++] = (char)k; addr[alen] = 0; } return true; }
        return true;
    }
    if (ffocus) {
        if (k == 27) { find_toggle(false); return true; }
        if (k == 13 || k == 2) { find_step(1); return true; }
        if (k == 1) { find_step(-1); return true; }
        if (k == 8) { if (flen > 0) { flen--; find_changed(); } return true; }
        if (k >= 32 && k < 127) { if (flen < 30) { fbuf[flen++] = (char)k; find_changed(); } return true; }
        return true;
    }
    int ph = vh();
    switch (k) {
        case 1: scroll -= 48; break;
        case 2: scroll += 48; break;
        case 17: scroll -= ph - 32; break;
        case 18: case ' ': scroll += ph - 32; break;
        case 14: scroll = 0; break;
        case 15: scroll = 1 << 20; break;
        case 3: step(-1); return true;
        case 4: step(1); return true;
        case 9: afocus = true; asel = true; return true;
        case 27: if (findopen) find_toggle(false); else { secpanel = false; } return true;
        case 'l': afocus = true; asel = true; return true;
        case '/': case 'f': find_toggle(true); return true;
        case 'r': show_current(scroll); return true;
        case 'h': go("about:home"); return true;
        case 't': new_tab(); return true;
        case 'w': close_tab(cur); return true;
        case 'd': toggle_bookmark(); return true;
        case 'u': { const char* u = tabs[cur].hist[tabs[cur].hi]; if (page && u && !sstart(u, "view-source:") && !sstart(u, "about:")) { char o[WEB_MAX_URL + 16]; scpy(o, "view-source:", 16); scpy(o + 12, u, (int)sizeof(o) - 12); go(o); } return true; }
        case 'n': case 'N': if (findopen) find_step(1); return true;
        default: return false;
    }
    clamp_scroll();
    return true;
}

// ---------------------------------------------------------------- start and stop
static bool b_tick(GWin* w) { (void)w; return false; }
static void b_init(GWin* w) {
    (void)w;
    for (int i = 0; i < MAX_TABS; i++) { tabs[i].used = false; tabs[i].hn = tabs[i].hi = 0; }
    page = 0; info = 0; nvis = 0; nallow = 0; scroll = 0; status[0] = 0; findopen = ffocus = afocus = secpanel = false; drag = false; hover = -1;
    html_visited_cb = visited_cb;
    nbm = web_bm_load(bm, WEB_MAX_BM);
    started = true; cur = 0; tabs[0].used = true; tabs[0].title[0] = 0;
    go("about:home");
}
static void b_close(GWin* w) {
    (void)w;
    drop_page();
    for (int i = 0; i < MAX_TABS; i++) if (tabs[i].used) free_tab(i);
    for (int i = 0; i < nvis; i++) web_free(vis[i].url);
    nvis = 0; started = false;
}

static void b_resize(GWin*, int cw, int ch) { PW = cw; PH = ch; if (scroll < 0) scroll = 0; }       // the page is laid out again by the renderer on the next draw
const GApp gapp_browser = { "Web", icon16_notes, 900, 600, b_init, b_draw, b_click, b_move, b_release, b_key, b_tick, b_close, b_resize };
