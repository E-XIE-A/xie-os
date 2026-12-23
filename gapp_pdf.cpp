// XIE PDF Reader: shows the TEXT of a PDF file (no pictures, no layout yet).
// How a PDF keeps its text: the pages are "content streams", little programs like  BT /F1 12 Tf 72 700 Td (Hello) Tj ET.
// Most are packed with zlib (/FlateDecode). We unpack every stream, and from the text operators (Tj, TJ, ' and ") we take the strings.
// Limits: PDFs whose fonts use their own number codes (many Word/Office exports with embedded fonts) give no readable text,
// and the reading order is the order the streams are stored in the file.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"
#include "gfx_fat.h"
#include "gfx_png.h"

void* kmalloc(unsigned int size);                       // kernel.cpp
void kfree(void* p);

#define PW 640
#define PH 520
#define MAX_FILE  (3u << 20)                            // 3 MB
#define MAX_TEXT  (256u << 10)                          // 256 KB of text
#define MAX_UNZIP (2u << 20)                            // one stream unpacked: 2 MB
#define MAX_LINES 12000
#define COLS 76                                         // letters per line on screen
#define VIS 28                                          // lines on screen
#define COL_TEXT 0x14202E
#define COL_DIM 0x8090A0

static FatEntry g_files[40]; static char g_dir[40][16]; static int g_nf = 0;   // the PDFs found, and the folder of each
static int g_view = 0;                                  // 0 = list of files, 1 = reading
static int g_pick = 0, g_top = 0;
static char* g_text = 0; static unsigned int g_tn = 0;
static unsigned int g_line[MAX_LINES]; static int g_nl = 0;
static unsigned int g_bad = 0, g_good = 0;              // letters we could not / could show
static char g_msg[80];

static void smsg(const char* s) { int i = 0; for (; s[i] && i < 79; i++) g_msg[i] = s[i]; g_msg[i] = 0; }
static bool same(const unsigned char* p, const char* s) { for (int i = 0; s[i]; i++) if (p[i] != (unsigned char)s[i]) return false; return true; }
static bool ends_pdf(const char* n) { int k = 0; while (n[k]) k++; return k > 4 && n[k - 4] == '.' && (n[k - 3] | 32) == 'p' && (n[k - 2] | 32) == 'd' && (n[k - 1] | 32) == 'f'; }

static void find_files() {
    static const char* const dirs[3] = { "/", "/Documents", "/Downloads" };
    static FatEntry list[64];
    g_nf = 0;
    if (!fat_ok()) return;
    for (int d = 0; d < 3; d++) {
        FatEntry dir; if (!fat_resolve(dirs[d], &dir)) continue;
        int n = fat_list(dir.cluster ? dir.cluster : fat_root(), list, 64);
        for (int i = 0; i < n && g_nf < 40; i++) if (!(list[i].attr & 0x10) && ends_pdf(list[i].name)) {
            g_files[g_nf] = list[i]; int k = 0; for (; dirs[d][k]; k++) g_dir[g_nf][k] = dirs[d][k]; g_dir[g_nf][k] = 0; g_nf++;
        }
    }
}

// ---- collecting text ----
static void put(char c) { if (g_tn < MAX_TEXT - 1) g_text[g_tn++] = c; }
static void newline() { if (g_tn && g_text[g_tn - 1] != '\n') put('\n'); }
static void put_byte(unsigned int b) {                  // one letter of a string, in the usual "WinAnsi" encoding
    if (b >= 32 && b < 127) { put((char)b); g_good++; return; }
    if (b == 0x92 || b == 0x91) { put('\''); g_good++; return; }
    if (b == 0x93 || b == 0x94) { put('"'); g_good++; return; }
    if (b == 0x96 || b == 0x97) { put('-'); g_good++; return; }
    if (b == 0x95) { put('*'); g_good++; return; }
    if (b >= 0xA0) { put('?'); g_good++; return; }      // accented letters: our font has no room for them yet
    if (b != 9 && b != 10 && b != 13) g_bad++;          // control codes = font numbers we cannot read
}
static bool is_space(unsigned char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == 0; }
static bool is_delim(unsigned char c) { return is_space(c) || c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']' || c == '/' || c == '%' || c == '{' || c == '}'; }
static int hexv(unsigned char c) { return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1; }

// Reads one content stream and adds its text. pend = strings seen since the last operator (they belong to it).
static void content(const unsigned char* d, unsigned int n) {
    static char pend[2048]; unsigned int pn = 0;
    int num[2] = { 0, 0 };                              // the last two numbers (whole part), for Td
    unsigned int i = 0;
    while (i < n) {
        unsigned char c = d[i];
        if (is_space(c)) { i++; continue; }
        if (c == '%') { while (i < n && d[i] != '\n' && d[i] != '\r') i++; continue; }
        if (c == '(') {                                 // (literal string) with \ escapes and nested ( )
            int depth = 1; i++;
            while (i < n && depth) {
                unsigned char x = d[i++];
                if (x == '\\' && i < n) {
                    unsigned char e = d[i++];
                    if (e >= '0' && e <= '7') { unsigned int v = e - '0'; for (int k = 0; k < 2 && i < n && d[i] >= '0' && d[i] <= '7'; k++) v = v * 8 + (d[i++] - '0'); x = (unsigned char)v; }
                    else x = e == 'n' ? 10 : e == 'r' ? 13 : e == 't' ? 9 : e == 'b' ? 8 : e == 'f' ? 12 : e;
                    if (e == '\n' || e == '\r') continue;
                } else if (x == '(') depth++;
                else if (x == ')') { if (--depth == 0) break; }
                if (pn < sizeof(pend)) pend[pn++] = (char)x;
            }
            continue;
        }
        if (c == '<' && i + 1 < n && d[i + 1] == '<') { i += 2; continue; }
        if (c == '>' && i + 1 < n && d[i + 1] == '>') { i += 2; continue; }
        if (c == '<') {                                 // <48656C6C6F> hex string
            i++; int hi = -1;
            while (i < n && d[i] != '>') { int v = hexv(d[i++]); if (v < 0) continue; if (hi < 0) hi = v; else { if (pn < sizeof(pend)) pend[pn++] = (char)(hi * 16 + v); hi = -1; } }
            if (hi >= 0 && pn < sizeof(pend)) pend[pn++] = (char)(hi * 16);
            i++; continue;
        }
        if (c == '[' || c == ']' || c == '{' || c == '}' || c == '>' || c == ')') { i++; continue; }
        if (c == '/') { i++; while (i < n && !is_delim(d[i])) i++; continue; }
        if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {   // a number: inside [ ] a big negative one means a space
            bool neg = c == '-'; int v = 0; i += (c == '-' || c == '+') ? 1 : 0;
            while (i < n && d[i] >= '0' && d[i] <= '9') { if (v < 100000) v = v * 10 + (d[i] - '0'); i++; }
            if (i < n && d[i] == '.') { i++; while (i < n && d[i] >= '0' && d[i] <= '9') i++; }
            if (neg) v = -v;
            num[0] = num[1]; num[1] = v;
            if (v < -180 && pn && pn < sizeof(pend) && pend[pn - 1] != ' ') pend[pn++] = 1;   // marker: "space here" (1 is never a real letter here)
            continue;
        }
        // an operator: a word of letters (or ' and ")
        unsigned int s = i; while (i < n && !is_delim(d[i])) i++;
        unsigned int len = i - s; if (!len) { i++; continue; }
        const unsigned char* op = d + s;
        bool show = (len == 2 && (same(op, "Tj") || same(op, "TJ"))) || (len == 1 && (op[0] == '\'' || op[0] == '"'));
        if (len == 1 && (op[0] == '\'' || op[0] == '"')) newline();
        if (show) { for (unsigned int k = 0; k < pn; k++) { if (pend[k] == 1) put(' '); else put_byte((unsigned char)pend[k]); } }
        else if (len == 2 && (same(op, "Td") || same(op, "TD"))) { if (num[1] != 0) newline(); else if (num[0] > 0 && g_tn && g_text[g_tn - 1] != ' ' && g_text[g_tn - 1] != '\n') put(' '); }
        else if (len == 2 && (same(op, "T*") || same(op, "ET"))) newline();
        else if (len == 2 && same(op, "Tm")) newline();
        pn = 0;
    }
    newline();
}

// ---- the whole file ----
static void read_pdf(const unsigned char* f, unsigned int n) {
    unsigned char* z = (unsigned char*)kmalloc(MAX_UNZIP);
    if (!z) { smsg("Out of memory."); return; }
    unsigned int streams = 0;
    for (unsigned int p = 0; p + 6 < n; p++) {
        if (!same(f + p, "stream") || (p >= 3 && same(f + p - 3, "end"))) continue;
        unsigned int ds = p + 6;
        if (ds < n && f[ds] == '\r') ds++;
        if (ds < n && f[ds] == '\n') ds++;
        unsigned int de = ds; while (de + 9 <= n && !same(f + de, "endstream")) de++;
        if (de + 9 > n) break;
        unsigned int dict = p > 2048 ? p - 2048 : 0;   // the dictionary before "stream": from the "obj" before it
        for (unsigned int q = p; q > dict + 3; q--) if (same(f + q - 3, "obj")) { dict = q; break; }
        bool flate = false, other = false, skip = false;
        for (unsigned int q = dict; q + 12 < p; q++) {
            if (same(f + q, "/FlateDecode")) flate = true;
            else if (same(f + q, "/Filter")) other = true;
            if (same(f + q, "/Image") || same(f + q, "/Length1") || same(f + q, "/XRef") || same(f + q, "/FontFile") || same(f + q, "/Metadata")) skip = true;
        }
        p = de + 8;
        if (skip || (other && !flate)) continue;
        const unsigned char* d = f + ds; unsigned int dn = de - ds;
        if (flate) { dn = png_unzip(d, dn, z, MAX_UNZIP); d = z; }
        bool bt = false; for (unsigned int q = 0; q + 2 < dn && !bt; q++) if (d[q] == 'B' && d[q + 1] == 'T' && is_space(d[q + 2])) bt = true;
        if (!bt) continue;
        content(d, dn); streams++;
        if (g_tn >= MAX_TEXT - 2) break;
    }
    kfree(z);
    if (!streams) smsg("No text found (a scanned PDF? its pages are pictures).");
    else if (g_bad > g_good) smsg("This PDF's fonts use their own codes: XIE cannot read its text yet.");
}
// cut the text into screen lines (at spaces where possible)
static void wrap() {
    g_nl = 0; unsigned int i = 0;
    while (i < g_tn && g_nl < MAX_LINES) {
        g_line[g_nl++] = i;
        unsigned int e = i, last_space = 0xFFFFFFFF;
        while (e < g_tn && g_text[e] != '\n' && e - i < COLS) { if (g_text[e] == ' ') last_space = e; e++; }
        if (e < g_tn && g_text[e] != '\n' && last_space != 0xFFFFFFFF && last_space > i) e = last_space;
        i = (e < g_tn && (g_text[e] == '\n' || g_text[e] == ' ')) ? e + 1 : e;
    }
}
static void open_file(int k) {
    char path[96]; int n = 0;
    for (int i = 0; g_dir[k][i]; i++) path[n++] = g_dir[k][i];
    if (n > 1) path[n++] = '/';
    for (int i = 0; g_files[k].name[i] && n < 95; i++) path[n++] = g_files[k].name[i];
    path[n] = 0;
    g_msg[0] = 0; g_tn = 0; g_bad = g_good = 0; g_top = 0;
    if (g_files[k].size > MAX_FILE) { smsg("The file is bigger than 3 MB."); return; }
    unsigned char* f = (unsigned char*)kmalloc(g_files[k].size + 16);
    if (!g_text) g_text = (char*)kmalloc(MAX_TEXT);
    if (!f || !g_text) { if (f) kfree(f); smsg("Out of memory."); return; }
    unsigned int got = 0;
    if (!fat_read_file(path, f, g_files[k].size, &got) || got < 8 || !same(f, "%PDF")) smsg("This is not a PDF file (or it could not be read).");
    else read_pdf(f, got);
    kfree(f);
    wrap();
    g_view = 1;
}

static void pdf_draw(GWin* w, int cx, int cy) {
    (void)w;
    gfx_fill(cx, cy, PW, PH, 0xFFFFFF);
    if (g_view == 0) {
        gfx_text_bold(cx + 12, cy + 10, "PDF files in /, /Documents and /Downloads:", COL_TEXT, -1);
        if (!g_nf) gfx_text(cx + 12, cy + 40, fat_ok() ? "None found. Copy a .pdf file into Documents." : "There is no data drive.", COL_DIM, -1);
        for (int i = 0; i < g_nf; i++) {
            int y = cy + 38 + i * 22;
            if (i == g_pick) gfx_fill(cx + 8, y - 2, PW - 16, 20, 0xDCE6F2);
            gfx_text(cx + 16, y, g_files[i].name, COL_TEXT, -1);
            gfx_text(cx + 430, y, g_dir[i], COL_DIM, -1);
        }
        gfx_text(cx + 12, cy + PH - 22, "Click a file or press Enter to open it.", COL_DIM, -1);
        return;
    }
    for (int r = 0; r < VIS && g_top + r < g_nl; r++) {
        int l = g_top + r; unsigned int s = g_line[l], e = (l + 1 < g_nl) ? g_line[l + 1] : g_tn;
        char t[COLS + 1]; int k = 0;
        for (unsigned int i = s; i < e && k < COLS; i++) if (g_text[i] != '\n') t[k++] = g_text[i];
        t[k] = 0;
        gfx_text(cx + 12, cy + 8 + r * 17, t, COL_TEXT, -1);
    }
    gfx_fill(cx, cy + PH - 28, PW, 28, 0xEEF3FA);
    char s[96]; int n = 0; const char* a = "Esc: back to the list   Up/Down, PgUp/PgDn: scroll   line ";
    while (*a) s[n++] = *a++;
    int v = g_nl ? g_top + 1 : 0; char t[8]; int k = 0; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) s[n++] = t[--k];
    s[n++] = '/'; v = g_nl; do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v); while (k) s[n++] = t[--k]; s[n] = 0;
    gfx_text(cx + 12, cy + PH - 22, g_msg[0] ? g_msg : s, g_msg[0] ? 0xB04030 : COL_DIM, -1);
}
static void scroll(int by) { g_top += by; if (g_top > g_nl - VIS) g_top = g_nl - VIS; if (g_top < 0) g_top = 0; }
static bool pdf_click(GWin* w, int x, int y) {
    (void)w; (void)x;
    if (g_view == 0) { int i = (y - 36) / 22; if (y >= 36 && i < g_nf) { g_pick = i; open_file(i); } return true; }
    return false;
}
static bool pdf_key(GWin* w, int key) {
    (void)w;
    if (g_view == 0) {
        if (key == 1 && g_pick > 0) { g_pick--; return true; }
        if (key == 2 && g_pick < g_nf - 1) { g_pick++; return true; }
        if (key == '\n' && g_nf) { open_file(g_pick); return true; }
        return false;
    }
    if (key == 27 || key == '\b') { g_view = 0; g_msg[0] = 0; find_files(); return true; }
    if (key == 1) { scroll(-1); return true; }
    if (key == 2) { scroll(1); return true; }
    if (key == 17) { scroll(-VIS + 1); return true; }
    if (key == 18 || key == ' ') { scroll(VIS - 1); return true; }
    if (key == 14) { g_top = 0; return true; }
    if (key == 15) { scroll(g_nl); return true; }
    return false;
}
static void pdf_init(GWin* w) { (void)w; g_view = 0; g_pick = 0; g_msg[0] = 0; find_files(); }
static void pdf_close(GWin* w) { (void)w; if (g_text) { kfree(g_text); g_text = 0; } g_tn = 0; g_nl = 0; }

const GApp gapp_pdf = { "PDF Reader", icon16_calc, PW, PH, pdf_init, pdf_draw, pdf_click, 0, 0, pdf_key, 0, pdf_close, 0 };
