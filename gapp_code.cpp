// XIE Code: a small code editor (dark theme, tabs, syntax colours, find/replace, undo, file tree).
// Everything big (text, line tables, undo history) lives on the heap (kmalloc); only small tables are static.
// Ctrl+N new, Ctrl+O open, Ctrl+S save, Ctrl+W close tab, Ctrl+F find, Ctrl+H replace, Ctrl+G go to line,
// Ctrl+Z undo, Ctrl+Y redo, Ctrl+C/X/V clipboard, Ctrl+A select all, Ctrl+D duplicate line, Ctrl+/ comment, Ctrl+B file tree.
#pragma GCC optimize("Os")     // keep this big file small: it is not speed critical
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_fat.h"
#include "gfx_assets.h"

extern "C" void* memmove(void* d, const void* s, unsigned int n);
extern "C" void* memcpy(void* d, const void* s, unsigned int n);
void* kmalloc(unsigned int size);
void kfree(void* p);
extern volatile unsigned int ticks;
extern bool shift_held;      // kernel.cpp: Shift is down
extern bool ctrl_held;       // kernel.cpp: Ctrl is down (added for this app)

// ---------- layout (pixels, relative to the client area) ----------
static int CW = 900, CH = 560;             // client size: changes when the window is maximised or resized
#define TOOL_H 32
#define TAB_Y 32
#define TAB_H 26
#define FIND_H 30
#define STATUS_H 22
#define SB_W 14                  // scrollbar width
#define SIDE_W 190               // file tree width
#define MAXBUF 8
#define MAXFILE (768 * 1024)     // biggest file we open
#define UNDO_OPS 300
#define UNDO_ARENA (48 * 1024)

// ---------- colours (dark theme) ----------
#define C_BG 0x1E1E1E
#define C_GUTTER 0x1E1E1E
#define C_LINENO 0x858585
#define C_LINENO_CUR 0xC6C6C6
#define C_CURLINE 0x282828
#define C_SEL 0x264F78
#define C_CARET 0xAEAFAD
#define C_MATCH 0x4B4220
#define C_MATCH_CUR 0x7A6A28
#define C_BRACKET 0x4A4A4A
#define C_PANEL 0x252526
#define C_BORDER 0x3C3C3C
#undef C_TEXT
#define C_TEXT 0xD4D4D4
#define C_ACCENT 0x007ACC
// token classes
enum { T_NORM = 0, T_KEY, T_TYPE, T_STR, T_NUM, T_COM, T_PRE, T_FUNC, T_PUNCT, T_COUNT };
static const unsigned int tok_col[T_COUNT] = { 0xD4D4D4, 0x569CD6, 0x4EC9B0, 0xCE9178, 0xB5CEA8, 0x6A9955, 0xC586C0, 0xDCDCAA, 0xB0B0B0 };
// languages
enum { L_PLAIN = 0, L_C, L_PY, L_JS, L_HTML, L_CSS, L_JSON, L_MD, L_ASM, L_SH, L_COUNT };
static const char* const lang_name[L_COUNT] = { "Plain Text", "C/C++", "Python", "JavaScript", "HTML", "CSS", "JSON", "Markdown", "Assembly", "Shell" };

// ---------- small helpers (no libc here) ----------
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
// copy at most n-1 characters and always end with 0
static void scpy(char* d, const char* s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
// write the decimal digits of v into o, return how many
static int num(char* o, unsigned v) { char t[12]; int n = 0, l = 0; if (!v) t[n++] = '0'; while (v) { t[n++] = (char)('0' + v % 10); v /= 10; } while (n) o[l++] = t[--n]; o[l] = 0; return l; }
// lower-case a letter (other characters unchanged)
static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_word(char c) { return is_alpha(c) || is_digit(c); }
static bool is_space(char c) { return c == ' ' || c == '\t'; }
// does the path end with the given extension (case-insensitive, extension without the dot)?
static bool ext_is(const char* p, const char* e) {
    int n = slen(p), m = slen(e);
    if (n <= m || p[n - m - 1] != '.') return false;
    for (int i = 0; i < m; i++) if (lc(p[n - m + i]) != lc(e[i])) return false;
    return true;
}
// decide the language from the file name
static int lang_for(const char* p) {
    static const char* const ex[][5] = {
        { 0, 0, 0, 0, 0 },
        { "c", "h", "cpp", "hpp", "cc" }, { "py", 0, 0, 0, 0 }, { "js", "mjs", "ts", "jsx", 0 },
        { "html", "htm", 0, 0, 0 }, { "css", 0, 0, 0, 0 }, { "json", 0, 0, 0, 0 }, { "md", "markdown", 0, 0, 0 },
        { "asm", "nasm", "s", "inc", 0 }, { "sh", "bash", 0, 0, 0 } };
    for (int l = 1; l < L_COUNT; l++) for (int k = 0; k < 5; k++) if (ex[l][k] && ext_is(p, ex[l][k])) return l;
    if (ext_is(p, "cxx") || ext_is(p, "hh")) return L_C;
    return L_PLAIN;
}

// ---------- one open file ("buffer") ----------
struct Op { int pos, len, off, group, cb; int type; };     // type 1 = text was inserted, 2 = text was deleted
struct Buf {
    bool used;
    char* t; int len, cap;              // the text and its size / capacity
    int* ls; unsigned char* hs; int nl, lscap;   // line start offsets, highlight state at each line start
    int hs_valid;                       // hs[] is valid for lines < hs_valid
    bool idx_dirty;                     // line table needs rebuilding
    int cur, anc;                       // caret offset, selection anchor (-1 = no selection)
    int want;                           // column that Up/Down try to keep (visual)
    int top, left;                      // first visible line / first visible column
    char path[128];
    bool mod, crlf;
    int lang;
    int ver;                            // grows with every edit (find cache)
    Op* ops; char* arena; int nops, utop, uused;   // undo history: ops[0..nops), utop = next op to undo is utop-1
    bool merge_ok;                      // may the next typed character join the previous undo step?
};
static Buf bufs[MAXBUF];
static int nb = 0, ab = 0;              // number of tabs, active tab
static int g_group = 1;                 // undo group counter

// make sure the line table exists and is up to date
static void index_lines(Buf* b) {
    if (!b->idx_dirty) return;
    int n = 1;
    for (int i = 0; i < b->len; i++) if (b->t[i] == '\n') n++;
    if (n + 2 > b->lscap) {
        int nc = n + 2 + 256;
        int* a = (int*)kmalloc((unsigned)nc * 4); unsigned char* h = (unsigned char*)kmalloc((unsigned)nc);
        if (!a || !h) { if (a) kfree(a); if (h) kfree(h); n = b->lscap - 2; }     // out of memory: ignore the extra lines
        else { if (b->ls) kfree(b->ls); if (b->hs) kfree(b->hs); b->ls = a; b->hs = h; b->lscap = nc; b->hs_valid = 0; }
    }
    int l = 0; b->ls[0] = 0;
    for (int i = 0; i < b->len && l + 1 < n; i++) if (b->t[i] == '\n') b->ls[++l] = i + 1;
    b->nl = l + 1; b->ls[b->nl] = b->len + 1;
    b->idx_dirty = false;
}
// which line holds offset pos (binary search)
static int line_of(Buf* b, int pos) {
    index_lines(b);
    int lo = 0, hi = b->nl - 1;
    while (lo < hi) { int m = (lo + hi + 1) / 2; if (b->ls[m] <= pos) lo = m; else hi = m - 1; }
    return lo;
}
// number of characters on line l (without the newline)
static int line_len(Buf* b, int l) { index_lines(b); int e = (l + 1 < b->nl) ? b->ls[l + 1] - 1 : b->len; return e - b->ls[l]; }
// visual column of the character at index idx on line l (tabs go to multiples of 4)
static int vcol(Buf* b, int l, int idx) {
    int s = b->ls[l], v = 0;
    for (int i = 0; i < idx; i++) v = (b->t[s + i] == '\t') ? (v / 4 + 1) * 4 : v + 1;
    return v;
}
// the reverse: which character index sits at visual column v (nearest)
static int idx_at_vcol(Buf* b, int l, int v) {
    int s = b->ls[l], n = line_len(b, l), x = 0;
    for (int i = 0; i < n; i++) {
        int w = (b->t[s + i] == '\t') ? (x / 4 + 1) * 4 : x + 1;
        if (v < x + (w - x + 1) / 2) return i;
        x = w;
    }
    return n;
}
static void free_buf(Buf* b) {
    if (b->t) kfree(b->t); if (b->ls) kfree(b->ls); if (b->hs) kfree(b->hs);
    if (b->ops) kfree(b->ops); if (b->arena) kfree(b->arena);
    b->used = false; b->t = 0; b->ls = 0; b->hs = 0; b->ops = 0; b->arena = 0;
}
// set up an empty buffer; returns false when memory ran out
static bool init_buf(Buf* b) {
    unsigned char* z = (unsigned char*)b; for (unsigned i = 0; i < sizeof(Buf); i++) z[i] = 0;
    b->cap = 4096; b->t = (char*)kmalloc((unsigned)b->cap);
    b->ops = (Op*)kmalloc(UNDO_OPS * sizeof(Op)); b->arena = (char*)kmalloc(UNDO_ARENA);
    if (!b->t || !b->ops || !b->arena) { free_buf(b); return false; }
    b->used = true; b->anc = -1; b->idx_dirty = true; b->t[0] = 0; b->lang = L_C;   // new files start as C/C++
    index_lines(b);
    return true;
}
// make room for n more characters
static bool grow(Buf* b, int n) {
    if (b->len + n + 1 <= b->cap) return true;
    if (b->len + n > MAXFILE) return false;
    int nc = b->cap; while (nc < b->len + n + 1) nc *= 2;
    char* a = (char*)kmalloc((unsigned)nc);
    if (!a) return false;
    memcpy(a, b->t, (unsigned)b->len + 1); kfree(b->t); b->t = a; b->cap = nc;
    return true;
}
// raw text changes (no undo record): used by the edit commands and by undo itself
static void raw_insert(Buf* b, int pos, const char* s, int n) {
    memmove(b->t + pos + n, b->t + pos, (unsigned)(b->len - pos + 1));
    for (int i = 0; i < n; i++) b->t[pos + i] = s[i];
    b->len += n; b->idx_dirty = true; b->ver++; b->mod = true;
    int l = line_of(b, pos); if (l < b->hs_valid) b->hs_valid = l;
}
static void raw_delete(Buf* b, int pos, int n) {
    int l = line_of(b, pos); if (l < b->hs_valid) b->hs_valid = l;
    memmove(b->t + pos, b->t + pos + n, (unsigned)(b->len - pos - n + 1));
    b->len -= n; b->idx_dirty = true; b->ver++; b->mod = true;
}
// throw away the oldest half of the undo history to make room
static void trim_undo(Buf* b) {
    int k = b->nops / 2; if (k < 1) k = 1;
    if (k >= b->nops) { b->nops = b->utop = b->uused = 0; return; }
    int base = b->ops[k].off;
    memmove(b->arena, b->arena + base, (unsigned)(b->uused - base)); b->uused -= base;
    for (int i = k; i < b->nops; i++) { b->ops[i - k] = b->ops[i]; b->ops[i - k].off -= base; }
    b->nops -= k; b->utop -= k; if (b->utop < 0) b->utop = 0;
}
// remember an edit so it can be undone. text = the inserted or the removed characters.
static void record(Buf* b, int type, int pos, const char* text, int n, bool merge) {
    if (n > UNDO_ARENA / 2) { b->nops = b->utop = b->uused = 0; return; }       // too big to remember
    if (b->utop < b->nops) {                                                      // a new edit ends the redo chain
        b->nops = b->utop; b->uused = b->nops ? b->ops[b->nops - 1].off + b->ops[b->nops - 1].len : 0;
    }
    if (merge && b->merge_ok && b->nops > 0) {
        Op* o = &b->ops[b->nops - 1];
        if (o->type == type && o->group == g_group && o->off + o->len == b->uused && b->uused + n <= UNDO_ARENA) {
            if (type == 1 && o->pos + o->len == pos) { for (int i = 0; i < n; i++) b->arena[b->uused + i] = text[i]; o->len += n; b->uused += n; return; }
            if (type == 2 && o->pos == pos) { for (int i = 0; i < n; i++) b->arena[b->uused + i] = text[i]; o->len += n; b->uused += n; return; }          // Del key
            if (type == 2 && pos + n == o->pos) {                                                                                                     // Backspace
                memmove(b->arena + o->off + n, b->arena + o->off, (unsigned)o->len);
                for (int i = 0; i < n; i++) b->arena[o->off + i] = text[i];
                o->pos = pos; o->len += n; b->uused += n; return;
            }
        }
    }
    while ((b->nops >= UNDO_OPS || b->uused + n > UNDO_ARENA) && b->nops > 0) trim_undo(b);
    Op* o = &b->ops[b->nops++];
    o->type = type; o->pos = pos; o->len = n; o->off = b->uused; o->group = g_group; o->cb = b->cur;
    for (int i = 0; i < n; i++) b->arena[b->uused + i] = text[i];
    b->uused += n; b->utop = b->nops;
}
// edit commands that also record undo information
static bool edit_insert(Buf* b, int pos, const char* s, int n, bool merge) {
    if (n <= 0) return true;
    if (!grow(b, n)) return false;
    record(b, 1, pos, s, n, merge); b->utop = b->nops;
    raw_insert(b, pos, s, n);
    return true;
}
static void edit_delete(Buf* b, int pos, int n, bool merge) {
    if (n <= 0) return;
    record(b, 2, pos, b->t + pos, n, merge); b->utop = b->nops;
    raw_delete(b, pos, n);
}
// Ctrl+Z: undo one group of operations
static bool do_undo(Buf* b) {
    if (b->utop == 0) return false;
    int g = b->ops[b->utop - 1].group, cb = b->cur;
    while (b->utop > 0 && b->ops[b->utop - 1].group == g) {
        Op* o = &b->ops[--b->utop];
        if (o->type == 1) raw_delete(b, o->pos, o->len); else raw_insert(b, o->pos, b->arena + o->off, o->len);
        cb = o->cb;
    }
    b->cur = cb > b->len ? b->len : cb; b->anc = -1; b->merge_ok = false;
    return true;
}
// Ctrl+Y: redo
static bool do_redo(Buf* b) {
    if (b->utop >= b->nops) return false;
    int g = b->ops[b->utop].group;
    while (b->utop < b->nops && b->ops[b->utop].group == g) {
        Op* o = &b->ops[b->utop++];
        if (o->type == 1) { if (grow(b, o->len)) raw_insert(b, o->pos, b->arena + o->off, o->len); b->cur = o->pos + o->len; }
        else { raw_delete(b, o->pos, o->len); b->cur = o->pos; }
    }
    b->anc = -1; b->merge_ok = false;
    return true;
}

// ---------- syntax highlighting ----------
// States kept between lines (stored per line in Buf::hs): 0 normal, 1 inside /* */, 2 inside ''' , 3 inside """,
// 4 inside <!-- -->, 5 inside a Markdown ``` block, 6 inside an HTML tag, 7 inside a JS `template`.
static unsigned char hcol[4100];          // token class of every character of the line being coloured

// is the word w (n chars) one of the space-separated words in list?
static bool in_list(const char* list, const char* w, int n, bool fold) {
    if (!list) return false;
    int i = 0;
    while (list[i]) {
        int j = i; while (list[j] && list[j] != ' ') j++;
        if (j - i == n) { bool ok = true; for (int k = 0; k < n; k++) { char a = w[k], c = list[i + k]; if (fold) { a = lc(a); } if (a != c) { ok = false; break; } } if (ok) return true; }
        i = j; while (list[i] == ' ') i++;
    }
    return false;
}
static const char* kw_list(int lang) {
    switch (lang) {
    case L_C: return "if else for while do switch case default break continue return goto sizeof typedef struct union enum class public private protected virtual static const volatile extern inline new delete this namespace using template typename operator try catch throw nullptr true false asm register auto constexpr override final explicit friend NULL";
    case L_PY: return "def class if elif else for while return import from as try except finally with lambda pass break continue in is not and or None True False yield raise global nonlocal assert del async await";
    case L_JS: return "function var let const if else for while do switch case default break continue return new delete this class extends super import export from async await try catch finally throw typeof instanceof in of null undefined true false yield static";
    case L_JSON: return "true false null";
    case L_SH: return "if then else elif fi for while do done case esac function in return exit break continue local export";
    case L_ASM: return "mov push pop add sub mul div inc dec jmp je jne jz jnz jg jl jge jle ja jb jae jbe call ret int cmp test and or xor not shl shr lea nop hlt cli sti in out loop rep movsb movsw movsd stosb stosd lodsb lodsd cld std iret pusha popa pushad popad leave enter db dw dd dq resb resw resd times equ section global extern org bits use16 use32 align";
    }
    return 0;
}
static const char* ty_list(int lang) {
    switch (lang) {
    case L_C: return "int char short long unsigned signed float double void bool size_t uint8_t uint16_t uint32_t uint64_t int8_t int16_t int32_t int64_t FILE string";
    case L_PY: return "int str float list dict set tuple bool self print len range";
    case L_JS: return "Array Object String Number Boolean Map Set Promise Math JSON console document window";
    case L_SH: return "echo cd ls cat grep sed awk mkdir rm cp mv chmod";
    case L_ASM: return "eax ebx ecx edx esi edi ebp esp ax bx cx dx si di bp sp al ah bl bh cl ch dl dh cs ds es fs gs ss cr0 cr3 byte word dword";
    }
    return 0;
}
// colour s[from..to) with class c
static void paint(int from, int to, int c) { for (int i = from; i < to; i++) hcol[i] = (unsigned char)c; }
// find the closer text starting at i; colours as cls up to and including it. Returns the new index, or -1 when it was not found.
static int skip_to(const char* s, int n, int i, const char* cl, int cls) {
    int m = slen(cl);
    for (; i < n; i++) {
        if (s[i] == '\\' && cls == T_STR && i + 1 < n && cl[0] != '-') { hcol[i] = hcol[i + 1] = (unsigned char)cls; i++; continue; }
        bool ok = i + m <= n; for (int k = 0; ok && k < m; k++) if (s[i + k] != cl[k]) ok = false;
        if (ok) { paint(i, i + m, cls); return i + m; }
        hcol[i] = (unsigned char)cls;
    }
    return -1;
}
// HTML line: tags, attributes, strings, comments
static int hl_html(const char* s, int n, int st) {
    int i = 0;
    while (i < n) {
        if (st == 4) { int e = skip_to(s, n, i, "-->", T_COM); if (e < 0) return 4; i = e; st = 0; continue; }
        if (st == 6) {
            char c = s[i];
            if (c == '>') { hcol[i++] = T_KEY; st = 0; }
            else if (c == '"' || c == '\'') { int j = i + 1; while (j < n && s[j] != c) j++; if (j < n) j++; paint(i, j, T_STR); i = j; }
            else if (is_alpha(c)) { int j = i; while (j < n && (is_word(s[j]) || s[j] == '-')) j++; paint(i, j, T_TYPE); i = j; }
            else { hcol[i++] = T_PUNCT; }
            continue;
        }
        char c = s[i];
        if (c == '<' && i + 3 < n && s[i + 1] == '!' && s[i + 2] == '-' && s[i + 3] == '-') { st = 4; continue; }
        if (c == '<') {
            int j = i + 1; if (j < n && (s[j] == '/' || s[j] == '!')) j++;
            while (j < n && (is_word(s[j]) || s[j] == '-')) j++;
            paint(i, j, T_KEY); i = j; st = 6; continue;
        }
        if (c == '&') { int j = i + 1; while (j < n && is_word(s[j])) j++; if (j < n && s[j] == ';') { j++; paint(i, j, T_NUM); i = j; continue; } }
        hcol[i++] = T_NORM;
    }
    return st;
}
// Markdown line: headings, quotes, bullets, code, links
static int hl_md(const char* s, int n, int st) {
    int i = 0; while (i < n && is_space(s[i])) i++;
    bool fence = (n - i >= 3 && s[i] == '`' && s[i + 1] == '`' && s[i + 2] == '`');
    if (fence) { paint(0, n, T_STR); return st == 5 ? 0 : 5; }
    if (st == 5) { paint(0, n, T_STR); return 5; }
    paint(0, n, T_NORM);
    if (i < n && s[i] == '#') { paint(0, n, T_KEY); return 0; }
    if (i < n && s[i] == '>') { paint(0, n, T_COM); return 0; }
    if (i + 1 < n && (s[i] == '-' || s[i] == '*' || s[i] == '+') && s[i + 1] == ' ') { hcol[i] = T_PRE; i += 2; }
    else if (i < n && is_digit(s[i])) { int j = i; while (j < n && is_digit(s[j])) j++; if (j < n && s[j] == '.') { paint(i, j + 1, T_PRE); i = j + 1; } }
    for (; i < n; i++) {
        if (s[i] == '`') { int j = i + 1; while (j < n && s[j] != '`') j++; if (j < n) { paint(i, j + 1, T_STR); i = j; } }
        else if (s[i] == '[') { int j = i + 1; while (j < n && s[j] != ']') j++; if (j < n) { paint(i, j + 1, T_FUNC); i = j; if (i + 1 < n && s[i + 1] == '(') { int k = i + 2; while (k < n && s[k] != ')') k++; if (k < n) { paint(i + 1, k + 1, T_NUM); i = k; } } } }
    }
    return 0;
}
// colour one line. s = the text, n = its length, st = state at the start. Fills hcol[] and returns the state at the end.
static int hl_line(int lang, const char* s, int n, int st) {
    if (n > 4096) n = 4096;
    for (int i = 0; i < n; i++) hcol[i] = T_NORM;
    if (lang == L_PLAIN) return 0;
    if (lang == L_HTML) return hl_html(s, n, st);
    if (lang == L_MD) return hl_md(s, n, st);
    int i = 0;
    const char* kw = kw_list(lang); const char* ty = ty_list(lang); bool fold = (lang == L_ASM);
    // continue a multi-line construct from the previous line
    if (st) {
        const char* cl = st == 1 ? "*/" : st == 2 ? "'''" : st == 3 ? "\"\"\"" : "`";
        int e = skip_to(s, n, 0, cl, st == 1 ? T_COM : T_STR);
        if (e < 0) return st;
        i = e; st = 0;
    }
    int first = 0; while (first < n && is_space(s[first])) first++;
    while (i < n) {
        char c = s[i], d = (i + 1 < n) ? s[i + 1] : 0;
        if (is_space(c)) { i++; continue; }
        // comments
        if (((lang == L_C || lang == L_JS) && c == '/' && d == '/') || ((lang == L_PY || lang == L_SH) && c == '#' && !(i > 0 && s[i - 1] == '$')) || (lang == L_ASM && c == ';')) { paint(i, n, T_COM); return 0; }
        if ((lang == L_C || lang == L_JS || lang == L_CSS) && c == '/' && d == '*') { int e = skip_to(s, n, i, "*/", T_COM); if (e < 0) return 1; i = e; continue; }
        if (lang == L_C && c == '#' && i == first) { paint(i, n, T_PRE); return 0; }
        if (lang == L_ASM && c == '%' && i == first) { paint(i, n, T_PRE); return 0; }
        // strings
        if (lang == L_PY && (c == '\'' || c == '"') && d == c && i + 2 < n && s[i + 2] == c) {
            int e = skip_to(s, n, i + 3, c == '"' ? "\"\"\"" : "'''", T_STR); paint(i, i + 3, T_STR);
            if (e < 0) return c == '"' ? 3 : 2; i = e; continue;
        }
        if (lang == L_JS && c == '`') { paint(i, i + 1, T_STR); int e = skip_to(s, n, i + 1, "`", T_STR); if (e < 0) return 7; i = e; continue; }
        if (c == '"' || (c == '\'' && lang != L_JSON)) {
            int j = i + 1; while (j < n && s[j] != c) { if (s[j] == '\\') j++; j++; }
            if (j < n) j++; if (j > n) j = n;
            int cls = T_STR;
            if (lang == L_JSON) { int k = j; while (k < n && is_space(s[k])) k++; if (k < n && s[k] == ':') cls = T_TYPE; }
            paint(i, j, cls); i = j; continue;
        }
        if (lang == L_SH && c == '$') { int j = i + 1; if (j < n && s[j] == '{') { while (j < n && s[j] != '}') j++; if (j < n) j++; } else while (j < n && (is_word(s[j]) || s[j] == '#' || s[j] == '?')) j++; paint(i, j, T_TYPE); i = j; continue; }
        if (lang == L_CSS && c == '@') { int j = i + 1; while (j < n && (is_word(s[j]) || s[j] == '-')) j++; paint(i, j, T_PRE); i = j; continue; }
        if (lang == L_CSS && (c == '#' || c == '.') && (is_alpha(d) || is_digit(d))) {
            int j = i + 1; while (j < n && (is_word(s[j]) || s[j] == '-')) j++;
            bool hex = c == '#' && (j - i == 4 || j - i == 7);
            paint(i, j, hex ? T_NUM : T_KEY); i = j; continue;
        }
        // numbers
        if (is_digit(c) || (c == '.' && is_digit(d) && lang != L_CSS) || (c == '-' && is_digit(d) && lang == L_CSS)) {
            int j = i + 1; while (j < n && (is_word(s[j]) || s[j] == '.' || s[j] == '%')) j++;
            paint(i, j, T_NUM); i = j; continue;
        }
        // words
        if (is_alpha(c) || (lang == L_ASM && (c == '.' || c == '$')) || (lang == L_CSS && c == '-')) {
            int j = i + 1; while (j < n && (is_word(s[j]) || (lang == L_CSS && s[j] == '-') || (lang == L_ASM && s[j] == '.'))) j++;
            int cls = T_NORM, wl = j - i;
            if (wl < 32) {
                if (in_list(kw, s + i, wl, fold)) cls = T_KEY;
                else if (in_list(ty, s + i, wl, fold)) cls = T_TYPE;
            }
            if (cls == T_NORM) {
                int k = j; while (k < n && is_space(s[k])) k++;
                if (lang == L_CSS) { if (k < n && s[k] == ':') cls = T_TYPE; }
                else if (lang == L_ASM) { if (k < n && s[k] == ':' && i == first) cls = T_FUNC; }
                else if (lang != L_JSON && k < n && s[k] == '(') cls = T_FUNC;
            }
            paint(i, j, cls); i = j; continue;
        }
        if (c == '{' || c == '}' || c == '(' || c == ')' || c == '[' || c == ']' || c == ';' || c == ',' || c == '.' || c == '+' || c == '-' || c == '*' || c == '/' || c == '=' || c == '<' || c == '>' || c == '!' || c == '&' || c == '|' || c == '^' || c == '~' || c == '%' || c == '?' || c == ':') hcol[i] = T_PUNCT;
        i++;
    }
    return st;
}
// make sure hs[l] (the state at the start of line l) is known: colour forward from the last valid line
static void ensure_state(Buf* b, int l) {
    index_lines(b);
    if (b->hs_valid < 1) { b->hs[0] = 0; b->hs_valid = 1; }
    while (b->hs_valid <= l && b->hs_valid < b->nl) {
        int k = b->hs_valid - 1;
        int e = hl_line(b->lang, b->t + b->ls[k], line_len(b, k), b->hs[k]);
        b->hs[k + 1] = (unsigned char)e; b->hs_valid++;
    }
}

// ---------- editor state shared by all tabs ----------
static int prompt = 0;                    // 0 none, 1 save as, 2 go to line, 3 "discard changes?" for closing a tab
static char pbuf[100]; static int plen = 0;
static int close_pending = -1;            // tab waiting for the discard answer
static char msg[64];
static bool find_open = false; static int focus = 0;      // focus: 0 editor, 1 find box, 2 replace box
static char fbuf[64], rbuf[64]; static int flen = 0, rlen = 0;
static bool fcase = false;
static int fc_total = 0, fc_idx = 0, fc_ver = -1, fc_cur = -1, fc_key = 0; static Buf* fc_buf = 0;
static bool side_open = false;
void u_clip_set(const char* text, int len);              // uapp_rt.cpp: the clipboard shared with every app
int  u_clip_get(char* dst, int room);
static char cbuf[4097];                                  // our copy of the clipboard text while we use it
static char req[128];                      // file the Files app asked us to open
static int drag = 0, drag_off = 0;         // 0 none, 1 text selecting, 2 editor scrollbar, 3 tree scrollbar

static void say(const char* t) { scpy(msg, t, 64); }
static Buf* cb() { return &bufs[ab]; }
static int ey() { return TAB_Y + TAB_H + (find_open ? FIND_H : 0); }
static int rows() { return (CH - STATUS_H - ey()) / 16; }
// width of the line-number column
static int gut(Buf* b) { index_lines(b); int d = 1, n = b->nl; while (n >= 10) { n /= 10; d++; } if (d < 3) d = 3; return d * 8 + 18; }
static int tx0(Buf* b) { return (side_open ? SIDE_W : 0) + gut(b) + 4; }
static int cols(Buf* b) { return (CW - SB_W - tx0(b)) / 8; }

// the selection as [s,e); false if nothing is selected
static bool sel_range(Buf* b, int* s, int* e) {
    if (b->anc < 0 || b->anc == b->cur) return false;
    *s = b->anc < b->cur ? b->anc : b->cur; *e = b->anc < b->cur ? b->cur : b->anc; return true;
}
// scroll so the caret is visible
static void scroll_to_cursor(Buf* b) {
    index_lines(b);
    int l = line_of(b, b->cur), v = vcol(b, l, b->cur - b->ls[l]), R = rows(), C = cols(b);
    if (l < b->top) b->top = l;
    if (l >= b->top + R) b->top = l - R + 1;
    if (v < b->left) b->left = v;
    if (v >= b->left + C) b->left = v - C + 1;
    if (b->top < 0) b->top = 0;
}
static void set_want(Buf* b) { int l = line_of(b, b->cur); b->want = vcol(b, l, b->cur - b->ls[l]); }
// move the caret; with Shift held the selection grows, otherwise it is cleared
static void move_to(Buf* b, int p, bool keep_want) {
    if (p < 0) p = 0; if (p > b->len) p = b->len;
    if (shift_held) { if (b->anc < 0) b->anc = b->cur; } else b->anc = -1;
    b->cur = p; if (!keep_want) set_want(b);
    b->merge_ok = false; scroll_to_cursor(b);
}
static void move_vert(Buf* b, int dl) {
    int l = line_of(b, b->cur) + dl;
    if (l < 0) { move_to(b, 0, false); return; }
    if (l >= b->nl) { move_to(b, b->len, false); return; }
    move_to(b, b->ls[l] + idx_at_vcol(b, l, b->want), true);
}
static int word_left(Buf* b, int p) { while (p > 0 && !is_word(b->t[p - 1])) p--; while (p > 0 && is_word(b->t[p - 1])) p--; return p; }
static int word_right(Buf* b, int p) { while (p < b->len && !is_word(b->t[p])) p++; while (p < b->len && is_word(b->t[p])) p++; return p; }
static void delete_selection(Buf* b) {
    int s, e; if (!sel_range(b, &s, &e)) { b->anc = -1; return; }
    edit_delete(b, s, e - s, false); b->cur = s; b->anc = -1;
}
// first non-blank character of line l
static int first_nonblank(Buf* b, int l) { int i = 0, n = line_len(b, l); while (i < n && is_space(b->t[b->ls[l] + i])) i++; return i; }
static char closer_of(char c) { return c == '(' ? ')' : c == '[' ? ']' : c == '{' ? '}' : 0; }

// type one printable character (with auto-closing brackets/quotes and smart "}")
static void type_char(Buf* b, char c) {
    bool had = b->anc >= 0 && b->anc != b->cur;
    if (had) { g_group++; delete_selection(b); b->merge_ok = false; }
    char nx = b->cur < b->len ? b->t[b->cur] : 0, pv = b->cur > 0 ? b->t[b->cur - 1] : 0;
    bool codey = b->lang != L_PLAIN && b->lang != L_MD;
    if ((c == ')' || c == ']' || c == '}' || ((c == '"' || c == '\'') && codey)) && nx == c) { b->cur++; b->merge_ok = false; b->anc = -1; scroll_to_cursor(b); set_want(b); return; }
    char cl = closer_of(c);
    bool quote = (c == '"' || c == '\'') && codey && !is_word(pv) && pv != c;
    if (cl || quote) {
        bool okn = nx == 0 || nx == '\n' || is_space(nx) || nx == ')' || nx == ']' || nx == '}' || nx == ',' || nx == ';';
        if (okn && !had) {
            char two[2] = { c, quote ? c : cl };
            g_group++; if (edit_insert(b, b->cur, two, 2, false)) b->cur++;
            b->merge_ok = false; scroll_to_cursor(b); set_want(b); return;
        }
    }
    if (c == '}') {                                       // line holds only blanks before the caret: step one level back
        int l = line_of(b, b->cur), st = b->ls[l], k = b->cur - st; bool blank = k > 0;
        for (int i = 0; i < k; i++) if (b->t[st + i] != ' ') blank = false;
        if (blank && nx == '\n' && l + 1 < b->nl) {        // an auto-inserted "}" waits on the next line: jump onto it instead of adding a second one
            int f2 = first_nonblank(b, l + 1);
            if (f2 < line_len(b, l + 1) && b->t[b->ls[l + 1] + f2] == '}' && f2 == (k >= 4 ? k - 4 : 0)) {
                g_group++; int from = b->ls[l], n = b->ls[l + 1] - from; edit_delete(b, from, n, false);
                b->cur = from + f2 + 1; b->anc = -1; b->merge_ok = false; scroll_to_cursor(b); set_want(b); return;
            }
        }
        if (blank) { int r = k >= 4 ? 4 : k; g_group++; edit_delete(b, b->cur - r, r, false); b->cur -= r; b->merge_ok = false; }
    }
    bool can = !had && b->merge_ok && (is_word(c) == is_word(pv)) && c != '\n';
    if (!can) g_group++;
    if (edit_insert(b, b->cur, &c, 1, can)) b->cur++; else say("Out of memory / file too big");
    b->merge_ok = true; b->anc = -1; scroll_to_cursor(b); set_want(b);
}
// insert a whole text at the caret (paste, replace selection)
static void insert_text(Buf* b, const char* s, int n) {
    g_group++; delete_selection(b);
    if (edit_insert(b, b->cur, s, n, false)) b->cur += n; else say("Out of memory / file too big");
    b->merge_ok = false; b->anc = -1; scroll_to_cursor(b); set_want(b);
}
// Enter: keep the indentation, add a level after { ( [ (or : in Python), split "{|}" onto three lines
static void new_line(Buf* b) {
    g_group++; delete_selection(b);
    int l = line_of(b, b->cur), st = b->ls[l];
    char tmp[200]; int n = 0; tmp[n++] = '\n';
    int ind = 0; while (ind < 60 && st + ind < b->cur && is_space(b->t[st + ind])) { tmp[n++] = b->t[st + ind]; ind++; }
    int k = b->cur; while (k > st && is_space(b->t[k - 1])) k--;
    char pc = k > st ? b->t[k - 1] : 0, nx = b->cur < b->len ? b->t[b->cur] : 0;
    bool more = (pc == '{' || pc == '(' || pc == '[' || (pc == ':' && b->lang == L_PY));
    int back = 0;
    if (more) for (int i = 0; i < 4; i++) tmp[n++] = ' ';
    int caret = n;
    if (more && closer_of(pc) && nx == closer_of(pc)) { tmp[n++] = '\n'; for (int i = 0; i < ind; i++) tmp[n++] = tmp[1 + i]; back = 1; }
    (void)back;
    if (edit_insert(b, b->cur, tmp, n, false)) b->cur += caret;
    b->merge_ok = false; b->anc = -1; scroll_to_cursor(b); set_want(b);
}
static void backspace(Buf* b) {
    if (b->anc >= 0 && b->anc != b->cur) { g_group++; delete_selection(b); b->merge_ok = false; scroll_to_cursor(b); set_want(b); return; }
    if (b->cur == 0) return;
    char pv = b->t[b->cur - 1], nx = b->cur < b->len ? b->t[b->cur] : 0;
    if (closer_of(pv) && nx == closer_of(pv)) { g_group++; edit_delete(b, b->cur - 1, 2, false); b->cur--; b->merge_ok = false; }
    else if ((pv == '"' || pv == '\'') && nx == pv && b->cur >= 2 && !is_word(b->t[b->cur - 2])) { g_group++; edit_delete(b, b->cur - 1, 2, false); b->cur--; b->merge_ok = false; }
    else {
        bool can = b->merge_ok; if (!can) g_group++;
        edit_delete(b, b->cur - 1, 1, can); b->cur--; b->merge_ok = true;
    }
    b->anc = -1; scroll_to_cursor(b); set_want(b);
}
static void delete_key(Buf* b) {
    if (b->anc >= 0 && b->anc != b->cur) { g_group++; delete_selection(b); b->merge_ok = false; scroll_to_cursor(b); return; }
    if (b->cur >= b->len) return;
    bool can = b->merge_ok; if (!can) g_group++;
    edit_delete(b, b->cur, 1, can); b->merge_ok = true; b->anc = -1; scroll_to_cursor(b);
}
// the line range touched by the selection (or the caret line)
static void sel_lines(Buf* b, int* l0, int* l1) {
    int s, e; if (!sel_range(b, &s, &e)) { s = e = b->cur; }
    *l0 = line_of(b, s); *l1 = line_of(b, e);
    if (*l1 > *l0 && e == b->ls[*l1]) (*l1)--;
}
static int adj(int x, int pos, int delta) {          // where offset x goes when delta characters appear (or vanish) at pos
    if (delta > 0) return x > pos ? x + delta : x;
    int r = -delta; if (x > pos) x -= (x - pos < r ? x - pos : r); return x;
}
// Tab / Shift+Tab on several lines
static void indent_lines(Buf* b, int dir) {
    int l0, l1; sel_lines(b, &l0, &l1); g_group++;
    for (int l = l1; l >= l0; l--) {
        int p = b->ls[l], ln = line_len(b, l);
        if (dir > 0) {
            if (ln == 0) continue;
            if (edit_insert(b, p, "    ", 4, false)) { b->cur = adj(b->cur, p, 4); if (b->anc >= 0) b->anc = adj(b->anc, p, 4); }
        } else {
            int r = 0; if (ln > 0 && b->t[p] == '\t') r = 1; else while (r < 4 && r < ln && b->t[p + r] == ' ') r++;
            if (r) { edit_delete(b, p, r, false); b->cur = adj(b->cur, p, -r); if (b->anc >= 0) b->anc = adj(b->anc, p, -r); }
        }
    }
    b->merge_ok = false; scroll_to_cursor(b); set_want(b);
}
// Ctrl+/ : add or remove the line comment marker
static void toggle_comment(Buf* b) {
    const char* tk = (b->lang == L_C || b->lang == L_JS) ? "// " : (b->lang == L_PY || b->lang == L_SH) ? "# " : b->lang == L_ASM ? "; " : 0;
    if (!tk) { say("No line comments for this language"); return; }
    int tl = slen(tk), l0, l1; sel_lines(b, &l0, &l1);
    bool all = true; int mn = 1000;
    for (int l = l0; l <= l1; l++) {
        int ln = line_len(b, l); if (first_nonblank(b, l) >= ln) continue;
        int f = first_nonblank(b, l); if (f < mn) mn = f;
        if (b->t[b->ls[l] + f] != tk[0] || (tl > 2 && b->t[b->ls[l] + f + 1] != tk[1])) all = false;
    }
    if (mn == 1000) return;
    g_group++;
    for (int l = l1; l >= l0; l--) {
        int ln = line_len(b, l), f = first_nonblank(b, l); if (f >= ln) continue;
        if (all) { int p = b->ls[l] + f, r = (tk[1] == ' ' ? 1 : 2); if (tl > 2) r = 2; if (b->t[p + r] == ' ') r++; edit_delete(b, p, r, false); b->cur = adj(b->cur, p, -r); if (b->anc >= 0) b->anc = adj(b->anc, p, -r); }
        else { int p = b->ls[l] + mn; if (edit_insert(b, p, tk, tl, false)) { b->cur = adj(b->cur, p, tl); if (b->anc >= 0) b->anc = adj(b->anc, p, tl); } }
    }
    b->merge_ok = false; scroll_to_cursor(b);
}
// Tab key: spaces up to the next multiple of 4 (or indent the selected lines)
static void tab_key(Buf* b) {
    int s, e;
    if (sel_range(b, &s, &e) && line_of(b, s) != line_of(b, e)) { indent_lines(b, 1); return; }
    int l = line_of(b, b->cur), n = 4 - vcol(b, l, b->cur - b->ls[l]) % 4;
    char sp[4] = { ' ', ' ', ' ', ' ' };
    g_group++; delete_selection(b); if (edit_insert(b, b->cur, sp, n, false)) b->cur += n;
    b->merge_ok = false; b->anc = -1; scroll_to_cursor(b); set_want(b);
}
// Ctrl+D: duplicate the selection, or the current line
static void duplicate(Buf* b) {
    int s, e; g_group++;
    if (sel_range(b, &s, &e)) { char* tmp = (char*)kmalloc((unsigned)(e - s)); if (!tmp) return; memcpy(tmp, b->t + s, (unsigned)(e - s)); edit_insert(b, e, tmp, e - s, false); kfree(tmp); b->cur = e + (e - s); b->anc = e; }
    else {
        int l = line_of(b, b->cur), n = line_len(b, l), st = b->ls[l];
        char* tmp = (char*)kmalloc((unsigned)n + 1); if (!tmp) return;
        tmp[0] = '\n'; memcpy(tmp + 1, b->t + st, (unsigned)n); edit_insert(b, st + n, tmp, n + 1, false); kfree(tmp); b->cur += n + 1;
    }
    b->merge_ok = false; scroll_to_cursor(b);
}
// clipboard: Ctrl+C / Ctrl+X (no selection = the whole line)
static void copy_sel(Buf* b, bool cut) {
    int s, e;
    if (!sel_range(b, &s, &e)) { int l = line_of(b, b->cur); s = b->ls[l]; e = s + line_len(b, l); if (e < b->len) e++; }
    if (e <= s) return;
    char* c = (char*)kmalloc((unsigned)(e - s) + 1); if (!c) { say("Out of memory"); return; }
    memcpy(c, b->t + s, (unsigned)(e - s)); { int cl = e - s; if (cl > 4096) cl = 4096; u_clip_set(c, cl); } kfree(c);
    if (cut) { g_group++; edit_delete(b, s, e - s, false); b->cur = s; b->anc = -1; b->merge_ok = false; scroll_to_cursor(b); set_want(b); say("Cut"); } else say("Copied");
}
static void paste(Buf* b) { int n = u_clip_get(cbuf, 4096); if (n <= 0) { say("Clipboard is empty"); return; } insert_text(b, cbuf, n); }
static void select_all(Buf* b) { b->anc = 0; b->cur = b->len; b->merge_ok = false; scroll_to_cursor(b); }
static void goto_line(Buf* b, int l) { index_lines(b); if (l < 1) l = 1; if (l > b->nl) l = b->nl; b->cur = b->ls[l - 1]; b->anc = -1; b->merge_ok = false; b->top = l - 1 - rows() / 2; if (b->top < 0) b->top = 0; set_want(b); scroll_to_cursor(b); }

// ---------- find / replace ----------
// does the search text match at offset p?
static bool match_at(Buf* b, int p) {
    if (flen == 0 || p < 0 || p + flen > b->len) return false;
    for (int i = 0; i < flen; i++) { char a = b->t[p + i], c = fbuf[i]; if (!fcase) { a = lc(a); c = lc(c); } if (a != c) return false; }
    return true;
}
// first match at or after start (wraps around); -1 if none
static int find_fwd(Buf* b, int start) {
    if (flen == 0) return -1;
    for (int k = 0; k <= b->len; k++) { int p = start + k; if (p > b->len) p -= b->len + 1; if (match_at(b, p)) return p; }
    return -1;
}
// last match that starts before start (wraps around); -1 if none
static int find_back(Buf* b, int start) {
    if (flen == 0) return -1;
    for (int k = 1; k <= b->len + 1; k++) { int p = start - k; if (p < 0) p += b->len + 1; if (match_at(b, p)) return p; }
    return -1;
}
static void select_match(Buf* b, int p) { b->anc = p; b->cur = p + flen; b->merge_ok = false; set_want(b); scroll_to_cursor(b); }
static void find_next(Buf* b, bool back) {
    if (flen == 0) return;
    int s, e, p;
    if (!sel_range(b, &s, &e)) s = e = b->cur;
    p = back ? find_back(b, s) : find_fwd(b, e);
    if (p < 0) { say("No matches"); return; }
    select_match(b, p);
}
static void replace_one(Buf* b) {
    int s, e;
    if (sel_range(b, &s, &e) && e - s == flen && match_at(b, s)) {
        g_group++; edit_delete(b, s, flen, false); edit_insert(b, s, rbuf, rlen, false);
        b->cur = s + rlen; b->anc = -1; b->merge_ok = false; scroll_to_cursor(b);
    }
    find_next(b, false);
}
static void replace_all(Buf* b) {
    if (flen == 0) return;
    int n = 0, p = 0; g_group++;
    while (n < 100000) {
        int q = -1; for (int k = p; k + flen <= b->len; k++) if (match_at(b, k)) { q = k; break; }
        if (q < 0) break;
        edit_delete(b, q, flen, false); edit_insert(b, q, rbuf, rlen, false); p = q + rlen; n++;
    }
    b->cur = 0; b->anc = -1; b->merge_ok = false; scroll_to_cursor(b);
    char t[40]; int k = num(t, (unsigned)n); scpy(t + k, " replaced", 40 - k); say(t);
}
// recount the matches when text, search or caret changed
static void find_stats(Buf* b) {
    int key = flen * 31 + (fcase ? 1 : 0); for (int i = 0; i < flen; i++) key = key * 33 + fbuf[i];
    if (fc_buf == b && fc_ver == b->ver && fc_cur == b->cur && fc_key == key) return;
    fc_buf = b; fc_ver = b->ver; fc_cur = b->cur; fc_key = key; fc_total = 0; fc_idx = 0;
    if (flen == 0) return;
    int s, e; if (!sel_range(b, &s, &e)) s = e = b->cur;
    for (int p = 0; p + flen <= b->len; p++) if (match_at(b, p)) { fc_total++; if (p <= s && (e - s != flen || p < s || true) && p + flen <= e && e - s == flen) fc_idx = fc_total; }
}
static void open_find(bool replace) {
    Buf* b = cb(); int s, e;
    if (sel_range(b, &s, &e) && e - s < 60 && line_of(b, s) == line_of(b, e)) { for (int i = 0; i < e - s; i++) fbuf[i] = b->t[s + i]; flen = e - s; fbuf[flen] = 0; }
    find_open = true; focus = replace ? 2 : 1; prompt = 0;
    scroll_to_cursor(b);
}

// ---------- files ----------
// "a.cpp" -> "/Documents/a.cpp"
static void normalise(const char* in, char* out) { out[0] = 0; if (in[0] != '/') scpy(out, "/Documents/", 128); int l = slen(out); scpy(out + l, in, 128 - l); }
// make the folders above the file when missing
static bool ensure_dirs(const char* p) {
    unsigned int dir = fat_root(); int i = 0;
    while (p[i]) {
        while (p[i] == '/') i++;
        char part[64]; int n = 0;
        while (p[i] && p[i] != '/' && n < 63) part[n++] = p[i++];
        part[n] = 0;
        if (!p[i]) break;
        FatEntry e;
        if (fat_find(dir, part, &e)) { if (!(e.attr & FAT_DIR)) return false; dir = e.cluster; }
        else { unsigned int c; if (!fat_mkdir(dir, part, &c)) return false; dir = c; }
    }
    return true;
}
// the file name part of a path
static const char* base_name(const char* p) { int n = slen(p), i = n; while (i > 0 && p[i - 1] != '/') i--; return p + i; }
// read a file into buffer b (replaces its text)
static bool load_into(Buf* b, const char* p) {
    FatEntry e;
    if (!fat_ok()) { say("No data drive"); return false; }
    if (!fat_resolve(p, &e) || (e.attr & FAT_DIR)) { say("File not found"); return false; }
    if (e.size > MAXFILE) { say("File is bigger than 768 KB"); return false; }
    int cap = 4096; while (cap < (int)e.size * 5 / 4 + 16) cap *= 2;
    char* t = (char*)kmalloc((unsigned)cap); if (!t) { say("Out of memory"); return false; }
    unsigned int got = 0;
    if (e.size && !fat_read_file(p, t, (unsigned)cap - 1, &got)) { kfree(t); say("Could not read the file"); return false; }
    int crs = 0, lfs = 0, n = 0;
    for (unsigned i = 0; i < got; i++) { char c = t[i]; if (c == '\r') { crs++; continue; } if (c == '\n') lfs++; t[n++] = c; }
    t[n] = 0;
    kfree(b->t); b->t = t; b->cap = cap; b->len = n; b->crlf = crs > 0 && crs >= lfs / 2;
    b->idx_dirty = true; b->hs_valid = 0; b->ver++; b->nops = b->utop = b->uused = 0;
    b->cur = 0; b->anc = -1; b->top = 0; b->left = 0; b->want = 0; b->mod = false; b->merge_ok = false;
    scpy(b->path, p, 128); b->lang = lang_for(p); index_lines(b);
    return true;
}
static bool save_buf(Buf* b, const char* p) {
    if (!fat_ok()) { say("No data drive"); return false; }
    index_lines(b);
    int extra = b->crlf ? b->nl : 0;
    char* out = (char*)kmalloc((unsigned)(b->len + extra + 1)); if (!out) { say("Out of memory"); return false; }
    int n = 0; for (int i = 0; i < b->len; i++) { if (b->crlf && b->t[i] == '\n') out[n++] = '\r'; out[n++] = b->t[i]; }
    bool ok = ensure_dirs(p) && fat_write_file(p, out, (unsigned)n);
    kfree(out);
    if (!ok) { say("Could not save (is the name allowed?)"); return false; }
    scpy(b->path, p, 128); b->mod = false; b->lang = lang_for(p); b->hs_valid = 0; say("Saved");
    return true;
}
// open an empty tab; returns its index or -1
static int new_tab() {
    if (nb >= MAXBUF) { say("Too many tabs (8)"); return -1; }
    if (!init_buf(&bufs[nb])) { say("Out of memory"); return -1; }
    ab = nb++; return ab;
}
static void close_tab(int i) {
    free_buf(&bufs[i]);
    for (int k = i; k + 1 < nb; k++) bufs[k] = bufs[k + 1];
    nb--; bufs[nb].used = false;
    if (nb == 0) { new_tab(); return; }
    if (ab >= nb) ab = nb - 1; else if (ab > i) ab--;
}
// open a file in a tab (switches to it when it is already open)
static void open_path(const char* p) {
    for (int i = 0; i < nb; i++) if (bufs[i].path[0] && slen(p) == slen(bufs[i].path)) { bool same = true; for (int k = 0; p[k]; k++) if (p[k] != bufs[i].path[k]) same = false; if (same) { ab = i; return; } }
    int t;
    if (nb == 1 && !bufs[0].path[0] && !bufs[0].mod && bufs[0].len == 0) t = 0;      // reuse the empty first tab
    else { t = new_tab(); if (t < 0) return; }
    if (load_into(&bufs[t], p)) { ab = t; say("Opened"); }
    else if (t != 0 || nb > 1) { close_tab(t); }
}
static void ask_save_as() { prompt = 1; Buf* b = cb(); scpy(pbuf, b->path[0] ? b->path : "/Documents/untitled.cpp", 100); plen = slen(pbuf); find_open = find_open; }
static void do_save() { Buf* b = cb(); if (b->path[0]) save_buf(b, b->path); else ask_save_as(); }
static void request_close(int i) {
    if (bufs[i].mod) { prompt = 3; close_pending = i; plen = 0; pbuf[0] = 0; }
    else close_tab(i);
}
void code_request_file(const char* p) { scpy(req, p, 128); }       // called by other apps (optional hook)
#ifdef UAPP_BUILD
void ua_app_open(const char* p) { scpy(req, p, 128); }              // ring 3: the kernel hands over a file name (picked up on the next tick)
#endif

// ---------- Open dialog ----------
static bool dlg = false;
static char dpath[128] = "/Documents";
static FatEntry* dent = 0; static int dn = 0, dsel = 0, dtop = 0;
static unsigned int dlast = 0; static int dlast_row = -1;
#define DLG_X 190
#define DLG_Y 90
#define DLG_W 520
#define DLG_H 380
#define DLG_ROWS 14
// read the folder shown in the dialog
static void dlg_load() {
    if (!dent) dent = (FatEntry*)kmalloc(200 * sizeof(FatEntry));
    dn = 0; dsel = 0; dtop = 0; if (!dent) return;
    FatEntry e;
    if (!fat_ok() || !fat_resolve(dpath, &e)) { say("Folder not found"); return; }
    int n = fat_list(e.cluster, dent, 200);
    // folders first: simple stable partition via a second pass
    FatEntry* tmp = (FatEntry*)kmalloc((unsigned)n * sizeof(FatEntry) + 8); if (!tmp) { dn = n; return; }
    int k = 0;
    for (int i = 0; i < n; i++) if (dent[i].attr & FAT_DIR) tmp[k++] = dent[i];
    for (int i = 0; i < n; i++) if (!(dent[i].attr & FAT_DIR)) tmp[k++] = dent[i];
    for (int i = 0; i < n; i++) dent[i] = tmp[i];
    kfree(tmp); dn = n;
}
static void dlg_up() {
    int n = slen(dpath); while (n > 1 && dpath[n - 1] != '/') n--;
    if (n > 1) n--; dpath[n] = 0; if (n == 0) { dpath[0] = '/'; dpath[1] = 0; }
    dlg_load();
}
// make a full path from the dialog folder and a name
static void dlg_full(const char* name, char* out) {
    scpy(out, dpath, 128); int l = slen(out); if (l > 1) out[l++] = '/'; scpy(out + l, name, 128 - l);
}
static void dlg_open_sel() {
    if (dsel < 0 || dsel >= dn) return;
    FatEntry* e = &dent[dsel]; char full[128]; dlg_full(e->name, full);
    if (e->attr & FAT_DIR) { scpy(dpath, full, 128); dlg_load(); }
    else { dlg = false; open_path(full); }
}
static void dlg_start() {
    dlg = true; prompt = 0;
    Buf* b = cb();
    if (b->path[0]) { scpy(dpath, b->path, 128); int n = slen(dpath); while (n > 1 && dpath[n - 1] != '/') n--; if (n > 1) n--; dpath[n] = 0; if (!dpath[0]) { dpath[0] = '/'; dpath[1] = 0; } }
    dlg_load();
}

// ---------- file tree (left side bar) ----------
struct TNode { char name[28]; unsigned int cluster; unsigned char depth, isdir, open; };
static TNode* tree = 0; static int tn = 0, ttop = 0;
#define TREE_MAX 400
// insert the children of folder node i after it
static void tree_expand(int i) {
    FatEntry* ents = (FatEntry*)kmalloc(64 * sizeof(FatEntry)); if (!ents) return;
    int n = fat_list(tree[i].cluster, ents, 64), add = 0;
    for (int pass = 0; pass < 2; pass++) for (int k = 0; k < n; k++) {
        bool d = (ents[k].attr & FAT_DIR) != 0; if ((pass == 0) != d) continue;
        if (ents[k].name[0] == '.' || tn + add + 1 >= TREE_MAX) continue;
        add++;
    }
    memmove(&tree[i + 1 + add], &tree[i + 1], (unsigned)(tn - i - 1) * sizeof(TNode));
    int w = i + 1;
    for (int pass = 0; pass < 2; pass++) for (int k = 0; k < n && w <= i + add; k++) {
        bool d = (ents[k].attr & FAT_DIR) != 0; if ((pass == 0) != d) continue;
        if (ents[k].name[0] == '.') continue;
        scpy(tree[w].name, ents[k].name, 28); tree[w].cluster = ents[k].cluster; tree[w].depth = (unsigned char)(tree[i].depth + 1); tree[w].isdir = d; tree[w].open = 0; w++;
    }
    tn += add; tree[i].open = 1; kfree(ents);
}
static void tree_collapse(int i) {
    int j = i + 1; while (j < tn && tree[j].depth > tree[i].depth) j++;
    memmove(&tree[i + 1], &tree[j], (unsigned)(tn - j) * sizeof(TNode)); tn -= j - i - 1; tree[i].open = 0;
}
static void tree_build() {
    if (!tree) tree = (TNode*)kmalloc(TREE_MAX * sizeof(TNode)); if (!tree) return;
    tn = 1; ttop = 0; scpy(tree[0].name, "Drive", 28); tree[0].cluster = fat_ok() ? fat_root() : 0; tree[0].depth = 0; tree[0].isdir = 1; tree[0].open = 0;
    if (fat_ok()) tree_expand(0);
}
// full path of tree node i
static void tree_path(int i, char* out) {
    char parts[8][28]; int np = 0, d = tree[i].depth;
    scpy(parts[np++], tree[i].name, 28);
    for (int j = i - 1; j >= 1 && np < 8; j--) if (tree[j].depth < d) { d = tree[j].depth; if (d == 0) break; scpy(parts[np++], tree[j].name, 28); }
    out[0] = 0; int l = 0;
    for (int k = np - 1; k >= 0; k--) { out[l++] = '/'; scpy(out + l, parts[k], 128 - l); l = slen(out); }
}

// ---------- drawing ----------
// toolbar buttons: id, label
static const char* const tb_label[12] = { "New", "Open", "Save", "Save As", "Undo", "Redo", "Cut", "Copy", "Paste", "Find", "Go to", "Files" };
// x position and width of toolbar button i
static void tb_geom(int i, int* x, int* w) {
    int px = 8;
    for (int k = 0; k <= i; k++) {
        int ww = slen(tb_label[k]) * 8 + 16;
        if (k == i) { *x = px; *w = ww; return; }
        px += ww + 4; if (k == 3 || k == 5 || k == 8 || k == 10) px += 10;
    }
}
// a dark push button
static void dbtn(int x, int y, int w, int h, const char* t, bool on, bool dim) {
    gfx_fill(x, y, w, h, on ? 0x0E639C : 0x3C3C3C); gfx_rect(x, y, w, h, on ? 0x1177BB : 0x555555);
    gfx_text(x + (w - gfx_text_width(t)) / 2, y + (h - 16) / 2, t, dim ? 0x777777 : 0xE8E8E8, -1);
}
static void draw_toolbar(int cx, int cy) {
    gfx_fill(cx, cy, CW, TOOL_H, 0x333333); gfx_hline(cx, cy + TOOL_H - 1, CW, 0x252526);
    Buf* b = cb();
    for (int i = 0; i < 12; i++) {
        int x, w; tb_geom(i, &x, &w);
        bool dim = (i == 4 && b->utop == 0) || (i == 5 && b->utop >= b->nops);
        dbtn(cx + x, cy + 4, w, 24, tb_label[i], (i == 9 && find_open) || (i == 11 && side_open), dim);
    }
}
// width of a tab
static int tab_w() { int w = (CW - 40) / (nb ? nb : 1); return w > 170 ? 170 : w; }
static void draw_tabs(int cx, int cy) {
    gfx_fill(cx, cy + TAB_Y, CW, TAB_H, 0x252526);
    int tw = tab_w();
    for (int i = 0; i < nb; i++) {
        int x = cx + 2 + i * tw, y = cy + TAB_Y;
        bool act = i == ab;
        gfx_fill(x, y + 2, tw - 2, TAB_H - 2, act ? C_BG : 0x2D2D2D);
        if (act) gfx_fill(x, y + 2, tw - 2, 2, C_ACCENT);
        const char* nm = bufs[i].path[0] ? base_name(bufs[i].path) : "Untitled";
        char t[40]; int maxc = (tw - 46) / 8; if (maxc > 36) maxc = 36; if (maxc < 3) maxc = 3;
        scpy(t, nm, maxc + 1);
        gfx_text(x + 18, y + 6, t, act ? 0xFFFFFF : 0x9D9D9D, -1);
        if (bufs[i].mod) gfx_fill(x + 6, y + 11, 6, 6, 0xE2A93B);                       // orange dot = unsaved
        gfx_text(x + tw - 20, y + 6, "x", act ? 0xE0E0E0 : 0x808080, -1);               // close button
    }
    if (nb < MAXBUF) gfx_text(cx + 2 + nb * tw + 8, cy + TAB_Y + 6, "+", 0xC0C0C0, -1);
}
// a text box with a caret when focused
static void textbox(int x, int y, int w, const char* s, int n, bool foc) {
    gfx_fill(x, y, w, 22, 0x3C3C3C); gfx_rect(x, y, w, 22, foc ? C_ACCENT : 0x555555);
    int vis = (w - 12) / 8, off = n > vis ? n - vis : 0;
    gfx_text(x + 6, y + 3, s + off, 0xE8E8E8, -1);
    if (foc) gfx_fill(x + 6 + (n - off) * 8, y + 3, 2, 16, 0xE8E8E8);
}
// layout of the find bar (x of each element)
#define F_BOX_X 44
#define F_BOX_W 180
#define F_PREV_X 230
#define F_NEXT_X 260
#define F_CASE_X 292
#define F_RLAB_X 334
#define F_RBOX_X 400
#define F_RBOX_W 150
#define F_REPL_X 556
#define F_ALL_X 626
#define F_X_X (CW - 32)
static void draw_find(int cx, int cy) {
    int y = cy + TAB_Y + TAB_H;
    gfx_fill(cx, y, CW, FIND_H, C_PANEL); gfx_hline(cx, y + FIND_H - 1, CW, 0x3C3C3C);
    gfx_text(cx + 8, y + 7, "Find", 0xCCCCCC, -1);
    textbox(cx + F_BOX_X, y + 4, F_BOX_W, fbuf, flen, focus == 1);
    dbtn(cx + F_PREV_X, y + 4, 26, 22, "<", false, false); dbtn(cx + F_NEXT_X, y + 4, 26, 22, ">", false, false);
    dbtn(cx + F_CASE_X, y + 4, 36, 22, "Aa", fcase, false);
    gfx_text(cx + F_RLAB_X, y + 7, "Replace", 0xCCCCCC, -1);
    textbox(cx + F_RBOX_X, y + 4, F_RBOX_W, rbuf, rlen, focus == 2);
    dbtn(cx + F_REPL_X, y + 4, 64, 22, "Replace", false, false); dbtn(cx + F_ALL_X, y + 4, 40, 22, "All", false, false);
    find_stats(cb());
    char t[40]; int n = 0;
    if (flen == 0) scpy(t, "", 40);
    else if (fc_total == 0) scpy(t, "No results", 40);
    else { if (fc_idx) n += num(t + n, (unsigned)fc_idx); else t[n++] = '-'; scpy(t + n, " of ", 40 - n); n += 4; n += num(t + n, (unsigned)fc_total); t[n] = 0; }
    gfx_text(cx + 676, y + 7, t, 0xCCCCCC, -1);
    gfx_text(cx + F_X_X, y + 7, "x", 0xE0E0E0, -1);
}
// geometry of the editor scroll thumb (y offset inside the track and height)
static void thumb(Buf* b, int* by, int* bh) {
    int th = CH - STATUS_H - ey(), R = rows();
    if (b->nl <= R) { *by = 0; *bh = th; return; }
    int h = th * R / b->nl; if (h < 24) h = 24;
    *bh = h; *by = (th - h) * b->top / (b->nl - R);
}
// find the bracket matching the one at the caret (offset or -1)
static int bracket_match(Buf* b, int* from) {
    int p = -1;
    if (b->cur < b->len && (closer_of(b->t[b->cur]) || b->t[b->cur] == ')' || b->t[b->cur] == ']' || b->t[b->cur] == '}')) p = b->cur;
    else if (b->cur > 0 && (closer_of(b->t[b->cur - 1]) || b->t[b->cur - 1] == ')' || b->t[b->cur - 1] == ']' || b->t[b->cur - 1] == '}')) p = b->cur - 1;
    if (p < 0) return -1;
    char c = b->t[p], o = c, k = closer_of(c);
    *from = p; int d = 0, steps = 0;
    if (k) { for (int i = p; i < b->len && steps < 40000; i++, steps++) { char x = b->t[i]; if (x == o) d++; else if (x == k) { d--; if (d == 0) return i; } } }
    else { o = c == ')' ? '(' : c == ']' ? '[' : '{'; for (int i = p; i >= 0 && steps < 40000; i--, steps++) { char x = b->t[i]; if (x == c) d++; else if (x == o) { d--; if (d == 0) return i; } } }
    return -1;
}
static void draw_editor(int cx, int cy) {
    Buf* b = cb(); index_lines(b);
    int top = ey(), R = rows(), C = cols(b), sw = side_open ? SIDE_W : 0, g = gut(b), x0 = cx + tx0(b);
    gfx_fill(cx + sw, cy + top, CW - sw, CH - STATUS_H - top, C_BG);
    gfx_fill(cx + sw, cy + top, g, CH - STATUS_H - top, C_GUTTER); gfx_vline(cx + sw + g - 1, cy + top, CH - STATUS_H - top, 0x2E2E2E);
    int s, e; bool has = sel_range(b, &s, &e);
    int cl = line_of(b, b->cur);
    int bm_from = -1, bm = bracket_match(b, &bm_from);
    gfx_clip(cx + sw, cy + top, CW - sw - SB_W, R * 16 + 2);
    for (int r = 0; r < R; r++) {
        int l = b->top + r; if (l >= b->nl) break;
        int y = cy + top + r * 16, st = b->ls[l], n = line_len(b, l);
        if (l == cl && !has) gfx_fill(cx + sw + g, y, CW - sw - g - SB_W, 16, C_CURLINE);
        // find matches
        if (find_open && flen > 0) {
            int ss, ee; bool hs = sel_range(b, &ss, &ee);
            for (int i = 0; i + flen <= n; i++) if (match_at(b, st + i)) {
                int va = vcol(b, l, i) - b->left, vz = vcol(b, l, i + flen) - b->left;
                bool curm = hs && ss == st + i && ee - ss == flen;
                if (vz > 0 && va < C) gfx_fill(x0 + (va < 0 ? 0 : va) * 8, y, (vz - (va < 0 ? 0 : va)) * 8, 16, curm ? C_MATCH_CUR : C_MATCH);
            }
        }
        // selection
        if (has && e > st && s <= st + n) {
            int a = (s > st ? s : st) - st, z = (e < st + n ? e : st + n) - st;
            int va = vcol(b, l, a) - b->left, vz = vcol(b, l, z) - b->left + (e > st + n ? 1 : 0);
            if (va < 0) va = 0; if (vz > C) vz = C;
            if (vz > va) gfx_fill(x0 + va * 8, y, (vz - va) * 8, 16, C_SEL);
        }
        // matching brackets
        if (bm >= 0) { int ps[2] = { bm_from, bm }; for (int k = 0; k < 2; k++) if (ps[k] >= st && ps[k] < st + n + 1 && ps[k] <= st + n) { int v = vcol(b, l, ps[k] - st) - b->left; if (v >= 0 && v < C) { gfx_fill(x0 + v * 8, y, 8, 16, C_BRACKET); gfx_rect(x0 + v * 8, y, 8, 16, 0x8A8A8A); } } }
        // line number
        char nb2[12]; int nd = num(nb2, (unsigned)l + 1);
        gfx_text(cx + sw + g - 10 - nd * 8, y, nb2, l == cl ? C_LINENO_CUR : C_LINENO, -1);
        // the text, coloured
        ensure_state(b, l);
        hl_line(b->lang, b->t + st, n, b->hs[l]);
        int vx = 0;
        for (int i = 0; i < n; i++) {
            unsigned char ch = (unsigned char)b->t[st + i];
            if (ch == '\t') { vx = (vx / 4 + 1) * 4; continue; }
            if (vx >= b->left + C) break;
            if (vx >= b->left && ch != ' ') gfx_char(x0 + (vx - b->left) * 8, y, ch < 32 ? '?' : ch, tok_col[i < 4096 ? hcol[i] : 0], -1);
            vx++;
        }
        if (l == cl) {                                          // the caret
            int v = vcol(b, l, b->cur - st) - b->left;
            if (v >= 0 && v <= C) gfx_fill(x0 + v * 8, y, 2, 16, C_CARET);
        }
    }
    gfx_noclip();
    // scrollbar
    int th = CH - STATUS_H - top, by, bh; thumb(b, &by, &bh);
    gfx_fill(cx + CW - SB_W, cy + top, SB_W, th, 0x252526);
    gfx_fill(cx + CW - SB_W + 2, cy + top + by, SB_W - 4, bh, drag == 2 ? 0x6E6E6E : 0x4A4A4A);
}
static void draw_side(int cx, int cy) {
    int top = ey(), h = CH - STATUS_H - top;
    gfx_fill(cx, cy + top, SIDE_W, h, C_PANEL); gfx_vline(cx + SIDE_W - 1, cy + top, h, 0x3C3C3C);
    gfx_text(cx + 10, cy + top + 3, "FILES", 0xBBBBBB, -1);
    int R = (h - 22) / 18; Buf* b = cb();
    if (!tree) tree_build();
    if (ttop > tn - R) ttop = tn - R; if (ttop < 0) ttop = 0;
    gfx_clip(cx, cy + top + 22, SIDE_W - 1, h - 22);
    for (int r = 0; r < R && ttop + r < tn; r++) {
        TNode* t = &tree[ttop + r]; int y = cy + top + 22 + r * 18, x = cx + 6 + t->depth * 10;
        bool curf = false;
        if (!t->isdir && b->path[0]) { char p[128]; tree_path(ttop + r, p); curf = true; for (int k = 0; ; k++) { if (p[k] != b->path[k]) { curf = false; break; } if (!p[k]) break; } }
        if (curf) gfx_fill(cx, y, SIDE_W - 1, 18, 0x37373D);
        if (t->isdir) gfx_text(x, y + 1, t->open ? "v" : ">", 0xAAAAAA, -1);
        char nm[28]; scpy(nm, t->name, 28); int maxc = (SIDE_W - 30 - t->depth * 10) / 8; if (maxc < 27) nm[maxc] = 0;
        gfx_text(x + 12, y + 1, nm, t->isdir ? 0xE8C170 : C_TEXT, -1);
    }
    gfx_noclip();
    if (tn > R) { int bh = (h - 22) * R / tn; if (bh < 16) bh = 16; int by = (h - 22 - bh) * ttop / (tn - R); gfx_fill(cx + SIDE_W - 7, cy + top + 22 + by, 5, bh, 0x4A4A4A); }
}
static void draw_prompt(int cx, int cy) {
    int py = cy + CH - STATUS_H - 34;
    gfx_fill(cx, py, CW, 34, 0x3A3A20); gfx_hline(cx, py, CW, 0xB0A040);
    if (prompt == 3) {
        char t[100]; scpy(t, "Discard unsaved changes to ", 100); int l = slen(t); scpy(t + l, close_pending >= 0 && bufs[close_pending].path[0] ? base_name(bufs[close_pending].path) : "Untitled", 100 - l);
        l = slen(t); scpy(t + l, "?   Y = discard, N / Esc = keep", 100 - l);
        gfx_text(cx + 10, py + 9, t, 0xFFF0B0, -1); return;
    }
    gfx_text(cx + 10, py + 9, prompt == 1 ? "Save as:" : "Go to line:", 0xFFF0B0, -1);
    gfx_fill(cx + 100, py + 5, CW - 230, 24, 0x1E1E1E); gfx_rect(cx + 100, py + 5, CW - 230, 24, 0xB0A040);
    int vis = (CW - 250) / 8, off = plen > vis ? plen - vis : 0;
    gfx_text(cx + 106, py + 9, pbuf + off, 0xE8E8E8, -1);
    gfx_fill(cx + 106 + (plen - off) * 8, py + 9, 2, 16, 0xE8E8E8);
    gfx_text(cx + CW - 120, py + 9, "Enter / Esc", 0xC8B860, -1);
}
static void draw_dialog(int cx, int cy) {
    int x = cx + DLG_X, y = cy + DLG_Y;
    gfx_blend(cx, cy + TOOL_H, CW, CH - TOOL_H, 0x000000, 90);
    gfx_fill(x, y, DLG_W, DLG_H, 0x252526); gfx_rect(x, y, DLG_W, DLG_H, 0x6A6A6A);
    gfx_fill(x, y, DLG_W, 28, 0x333333); gfx_text(x + 10, y + 6, "Open file", 0xFFFFFF, -1);
    gfx_fill(x + 8, y + 34, DLG_W - 80, 22, 0x1E1E1E); gfx_rect(x + 8, y + 34, DLG_W - 80, 22, 0x555555);
    char pt[64]; scpy(pt, dpath, 64); gfx_text(x + 14, y + 37, pt, 0xE8E8E8, -1);
    dbtn(x + DLG_W - 60, y + 34, 50, 22, "Up", false, false);
    int ly = y + 62;
    gfx_fill(x + 8, ly, DLG_W - 16, DLG_ROWS * 20, 0x1E1E1E);
    for (int r = 0; r < DLG_ROWS && dtop + r < dn; r++) {
        FatEntry* e = &dent[dtop + r]; int yy = ly + r * 20;
        if (dtop + r == dsel) gfx_fill(x + 8, yy, DLG_W - 16, 20, 0x094771);
        char nm[48]; scpy(nm, e->name, 40); if (e->attr & FAT_DIR) { int l = slen(nm); nm[l] = '/'; nm[l + 1] = 0; }
        gfx_text(x + 14, yy + 2, nm, (e->attr & FAT_DIR) ? 0xE8C170 : C_TEXT, -1);
        if (!(e->attr & FAT_DIR)) { char sz[16]; int n = num(sz, (e->size + 1023) / 1024); scpy(sz + n, " KB", 16 - n); gfx_text(x + DLG_W - 24 - slen(sz) * 8, yy + 2, sz, 0x9D9D9D, -1); }
    }
    if (dn == 0) gfx_text(x + 14, ly + 4, "(empty folder)", 0x808080, -1);
    dbtn(x + DLG_W - 180, y + DLG_H - 34, 80, 26, "Open", true, false); dbtn(x + DLG_W - 92, y + DLG_H - 34, 80, 26, "Cancel", false, false);
    gfx_text(x + 10, y + DLG_H - 30, "Enter opens, Backspace goes up", 0x808080, -1);
}
static void draw_status(int cx, int cy) {
    Buf* b = cb(); int y = cy + CH - STATUS_H;
    gfx_fill(cx, y, CW, STATUS_H, C_ACCENT);
    int l = line_of(b, b->cur); char t[100]; int n = 0;
    scpy(t, "Ln ", 100); n = 3; n += num(t + n, (unsigned)l + 1);
    scpy(t + n, ", Col ", 100 - n); n += 6; n += num(t + n, (unsigned)(vcol(b, l, b->cur - b->ls[l]) + 1));
    int s, e; if (sel_range(b, &s, &e)) { scpy(t + n, "  (", 100 - n); n += 3; n += num(t + n, (unsigned)(e - s)); scpy(t + n, " selected)", 100 - n); n += 10; }
    gfx_text(cx + 10, y + 3, t, 0xFFFFFF, -1);
    if (b->mod) gfx_text(cx + 270, y + 3, "Modified", 0xFFE9A0, -1);
    if (msg[0]) gfx_text(cx + 360, y + 3, msg, 0xFFFFFF, -1);
    gfx_text(cx + CW - 12 - slen(lang_name[b->lang]) * 8, y + 3, lang_name[b->lang], 0xFFFFFF, -1);
    gfx_text(cx + CW - 180, y + 3, b->crlf ? "CRLF" : "LF", 0xFFFFFF, -1);
    gfx_text(cx + CW - 260, y + 3, "Spaces: 4", 0xFFFFFF, -1);
}
static void code_draw(GWin* w, int cx, int cy) {
    (void)w;
    gfx_fill(cx, cy, CW, CH, C_BG);
    draw_toolbar(cx, cy); draw_tabs(cx, cy);
    if (find_open) draw_find(cx, cy);
    draw_editor(cx, cy);
    if (side_open) draw_side(cx, cy);
    if (prompt) draw_prompt(cx, cy);
    draw_status(cx, cy);
    if (dlg) draw_dialog(cx, cy);
}

// ---------- actions and input ----------
// run toolbar action id (also used by the Ctrl shortcuts)
static void do_action(int id) {
    Buf* b = cb();
    switch (id) {
    case 0: new_tab(); break;
    case 1: dlg_start(); break;
    case 2: do_save(); break;
    case 3: ask_save_as(); break;
    case 4: if (!do_undo(b)) say("Nothing to undo"); else scroll_to_cursor(b); break;
    case 5: if (!do_redo(b)) say("Nothing to redo"); else scroll_to_cursor(b); break;
    case 6: copy_sel(b, true); break;
    case 7: copy_sel(b, false); break;
    case 8: paste(b); break;
    case 9: if (find_open) { find_open = false; focus = 0; } else open_find(false); break;
    case 10: prompt = 2; pbuf[0] = 0; plen = 0; break;
    case 11: side_open = !side_open; if (side_open) tree_build(); break;
    }
    if (nb > 0) scroll_to_cursor(cb());
}
// Enter in the "Save as" / "Go to line" prompt
static void finish_prompt() {
    int p = prompt; prompt = 0;
    if (!pbuf[0]) return;
    if (p == 1) { char full[128]; normalise(pbuf, full); save_buf(cb(), full); }
    else if (p == 2) { int v = 0; for (int i = 0; pbuf[i]; i++) if (is_digit(pbuf[i])) v = v * 10 + (pbuf[i] - '0'); goto_line(cb(), v); }
}
// x pixel -> character index on line l of buffer b
static int pick_idx(Buf* b, int l, int x) { return idx_at_vcol(b, l, (x - tx0(b) + 4) / 8 + b->left); }
static unsigned int last_click = 0; static int last_click_pos = -1;
static bool code_click(GWin* w, int x, int y) {
    (void)w;
    msg[0] = 0; Buf* b = cb(); int top = ey();
    if (dlg) {
        int lx = x - DLG_X, ly = y - DLG_Y;
        if (lx < 0 || ly < 0 || lx >= DLG_W || ly >= DLG_H) return true;
        if (ly >= 34 && ly < 56 && lx >= DLG_W - 60 && lx < DLG_W - 10) dlg_up();
        else if (ly >= DLG_H - 34 && ly < DLG_H - 8 && lx >= DLG_W - 180 && lx < DLG_W - 100) dlg_open_sel();
        else if (ly >= DLG_H - 34 && ly < DLG_H - 8 && lx >= DLG_W - 92 && lx < DLG_W - 12) dlg = false;
        else if (ly >= 62 && ly < 62 + DLG_ROWS * 20) {
            int row = dtop + (ly - 62) / 20;
            if (row < dn) { if (row == dlast_row && ticks - dlast < 60) dlg_open_sel(); else { dsel = row; dlast_row = row; dlast = ticks; } }
        }
        return true;
    }
    if (prompt) return true;
    if (y < TOOL_H) {
        for (int i = 0; i < 12; i++) { int bx, bw; tb_geom(i, &bx, &bw); if (x >= bx && x < bx + bw && y >= 4 && y < 28) do_action(i); }
        return true;
    }
    if (y < TAB_Y + TAB_H) {
        int tw = tab_w(), i = (x - 2) / tw;
        if (x >= 2 && i < nb) { int tx = 2 + i * tw; if (x >= tx + tw - 26) request_close(i); else ab = i; }
        else if (x >= 2 + nb * tw && x < 2 + nb * tw + 28) new_tab();
        return true;
    }
    if (find_open && y < top) {
        int fx = x; focus = 0;
        if (fx >= F_BOX_X && fx < F_BOX_X + F_BOX_W) focus = 1;
        else if (fx >= F_RBOX_X && fx < F_RBOX_X + F_RBOX_W) focus = 2;
        else if (fx >= F_PREV_X && fx < F_PREV_X + 26) { find_next(b, true); }
        else if (fx >= F_NEXT_X && fx < F_NEXT_X + 26) { find_next(b, false); }
        else if (fx >= F_CASE_X && fx < F_CASE_X + 36) fcase = !fcase;
        else if (fx >= F_REPL_X && fx < F_REPL_X + 64) replace_one(b);
        else if (fx >= F_ALL_X && fx < F_ALL_X + 40) replace_all(b);
        else if (fx >= F_X_X - 6) { find_open = false; focus = 0; }
        return true;
    }
    if (y >= CH - STATUS_H) {
        if (x >= CW - 110) { b->lang = (b->lang + 1) % L_COUNT; b->hs_valid = 0; }
        else if (x >= CW - 190 && x < CW - 130) { b->crlf = !b->crlf; b->mod = true; }
        return true;
    }
    if (side_open && x < SIDE_W) {
        int h = CH - STATUS_H - top, R = (h - 22) / 18;
        if (y < top + 22 || !tree) return true;
        if (x >= SIDE_W - 9 && tn > R) { drag = 3; int by = (h - 22 - 16) * 0; (void)by; ttop = (y - top - 22) * tn / (h - 22) - R / 2; if (ttop < 0) ttop = 0; if (ttop > tn - R) ttop = tn - R; return true; }
        int i = ttop + (y - top - 22) / 18;
        if (i >= 0 && i < tn) {
            if (tree[i].isdir) { if (tree[i].open) tree_collapse(i); else tree_expand(i); }
            else { char p[128]; tree_path(i, p); open_path(p); focus = 0; }
        }
        return true;
    }
    focus = 0;
    int R = rows(), th = CH - STATUS_H - top;
    if (x >= CW - SB_W) {                                   // the scrollbar
        int by, bh; thumb(b, &by, &bh); int ry = y - top;
        if (ry >= by && ry < by + bh) { drag = 2; drag_off = ry - by; }
        else if (b->nl > R) { b->top += ry < by ? -R : R; if (b->top > b->nl - R) b->top = b->nl - R; if (b->top < 0) b->top = 0; }
        (void)th; return true;
    }
    if (x >= tx0(b) - 4 || true) {
        int l = b->top + (y - top) / 16; if (l >= b->nl) l = b->nl - 1; if (l < 0) l = 0;
        int p = b->ls[l] + pick_idx(b, l, x);
        if (ticks - last_click < 50 && p == last_click_pos) {          // double click selects the word
            int s = p, e = p; while (s > 0 && is_word(b->t[s - 1])) s--; while (e < b->len && is_word(b->t[e])) e++;
            b->anc = s; b->cur = e; last_click = 0; drag = 0; return true;
        }
        last_click = ticks; last_click_pos = p;
        if (shift_held) { if (b->anc < 0) b->anc = b->cur; } else b->anc = p;
        b->cur = p; b->merge_ok = false; set_want(b); drag = 1;
    }
    return true;
}
static bool code_move(GWin* w, int x, int y, bool down) {
    (void)w;
    if (!down) { drag = 0; return false; }
    Buf* b = cb(); int top = ey(), R = rows();
    if (drag == 1) {
        int l = b->top + (y - top) / 16; if (y < top) l = b->top - 1 - (top - y) / 16;
        if (l < 0) l = 0; if (l >= b->nl) l = b->nl - 1;
        b->cur = b->ls[l] + pick_idx(b, l, x); set_want(b); scroll_to_cursor(b);
        return true;
    }
    if (drag == 2) {
        int by, bh; thumb(b, &by, &bh); int th = CH - STATUS_H - top;
        if (b->nl > R && th > bh) { int nby = y - top - drag_off; if (nby < 0) nby = 0; if (nby > th - bh) nby = th - bh; b->top = nby * (b->nl - R) / (th - bh); }
        return true;
    }
    if (drag == 3 && tree) {
        int h = CH - STATUS_H - top, Rt = (h - 22) / 18;
        ttop = (y - top - 22) * tn / (h - 22) - Rt / 2; if (ttop > tn - Rt) ttop = tn - Rt; if (ttop < 0) ttop = 0; return true;
    }
    return false;
}
static bool code_release(GWin* w, int x, int y) { (void)w; (void)x; (void)y; drag = 0; return true; }

// keys inside the Open dialog
static bool dlg_key(int key) {
    if (key == 27) dlg = false;
    else if (key == 1) { if (dsel > 0) dsel--; }
    else if (key == 2) { if (dsel < dn - 1) dsel++; }
    else if (key == 17) { dsel -= DLG_ROWS; if (dsel < 0) dsel = 0; }
    else if (key == 18) { dsel += DLG_ROWS; if (dsel > dn - 1) dsel = dn - 1; if (dsel < 0) dsel = 0; }
    else if (key == 14) dsel = 0;
    else if (key == 15) dsel = dn > 0 ? dn - 1 : 0;
    else if (key == 13 || key == '\n') dlg_open_sel();
    else if (key == 8) dlg_up();
    if (dsel < dtop) dtop = dsel; if (dsel >= dtop + DLG_ROWS) dtop = dsel - DLG_ROWS + 1;
    return true;
}
// Ctrl + key shortcuts; returns true when handled
static bool ctrl_key(Buf* b, int key) {
    char k = lc((char)key);
    if (key == 9) { if (nb > 1) ab = shift_held ? (ab + nb - 1) % nb : (ab + 1) % nb; return true; }
    if (k >= '1' && k <= '8') { if (k - '1' < nb) ab = k - '1'; return true; }
    switch (k) {
    case 'n': do_action(0); break;
    case 'o': do_action(1); break;
    case 's': if (shift_held) do_action(3); else do_action(2); break;
    case 'w': request_close(ab); break;
    case 'f': open_find(false); break;
    case 'h': open_find(true); break;
    case 'g': do_action(10); break;
    case 'z': if (shift_held) do_action(5); else do_action(4); break;
    case 'y': do_action(5); break;
    case 'x': if (focus == 0) copy_sel(b, true); break;
    case 'c': if (focus == 0) copy_sel(b, false); break;
    case 'v':
        if (focus == 0) paste(b);
        else { int cn = u_clip_get(cbuf, 4096); char* d = focus == 1 ? fbuf : rbuf; int* n = focus == 1 ? &flen : &rlen; for (int i = 0; i < cn && cbuf[i] != '\n' && *n < 62; i++) d[(*n)++] = cbuf[i]; d[*n] = 0; }
        break;
    case 'a': if (focus == 0) select_all(b); break;
    case 'd': if (focus == 0) duplicate(b); break;
    case '/': if (focus == 0) toggle_comment(b); break;
    case 'b': do_action(11); break;
    case 'l': if (focus == 0) { int l = line_of(b, b->cur); b->anc = b->ls[l]; b->cur = b->ls[l] + line_len(b, l); if (b->cur < b->len) b->cur++; } break;
    default: break;
    }
    return true;
}
// typing into the find / replace boxes
static bool box_key(Buf* b, int key) {
    char* d = focus == 1 ? fbuf : rbuf; int* n = focus == 1 ? &flen : &rlen;
    if (key == 27) { find_open = false; focus = 0; }
    else if (key == 9) focus = focus == 1 ? 2 : 1;
    else if (key == 13 || key == '\n') { if (focus == 1) find_next(b, shift_held); else replace_one(b); }
    else if (key == 8) { if (*n > 0) { d[--(*n)] = 0; if (focus == 1) { int s, e; if (!sel_range(b, &s, &e)) s = b->cur; int p = find_fwd(b, s); if (p >= 0) select_match(b, p); } } }
    else if (key >= 32 && key < 127 && *n < 62) {
        d[(*n)++] = (char)key; d[*n] = 0;
        if (focus == 1) { int s, e; if (!sel_range(b, &s, &e)) s = b->cur; int p = find_fwd(b, s); if (p >= 0) select_match(b, p); }
    }
    return true;
}
static bool code_key(GWin* w, int key) {
    (void)w;
    msg[0] = 0; Buf* b = cb();
    if (dlg) return dlg_key(key);
    if (prompt == 3) {
        if (key == 'y' || key == 'Y') { int i = close_pending; prompt = 0; close_pending = -1; if (i >= 0 && i < nb) close_tab(i); }
        else if (key == 'n' || key == 'N' || key == 27) { prompt = 0; close_pending = -1; }
        return true;
    }
    if (prompt) {
        if (key == 27) { prompt = 0; return true; }
        if (key == 13 || key == '\n') { finish_prompt(); return true; }
        if (key == 8) { if (plen > 0) pbuf[--plen] = 0; return true; }
        if (key >= 32 && key < 127 && plen < 96 && (prompt == 1 || is_digit((char)key))) { pbuf[plen++] = (char)key; pbuf[plen] = 0; }
        return true;
    }
    if (ctrl_held) {
        // Ctrl + arrows / Home / End move by words / to the file ends (only in the editor)
        if (focus == 0 && key == 3) { move_to(b, word_left(b, b->cur), false); return true; }
        if (focus == 0 && key == 4) { move_to(b, word_right(b, b->cur), false); return true; }
        if (focus == 0 && key == 14) { move_to(b, 0, false); return true; }
        if (focus == 0 && key == 15) { move_to(b, b->len, false); return true; }
        return ctrl_key(b, key);
    }
    if (focus != 0) return box_key(b, key);
    bool changed_view = true;
    if (key == 13 || key == '\n') new_line(b);
    else if (key == 9) { if (shift_held) { indent_lines(b, -1); } else tab_key(b); }
    else if (key >= 32 && key < 127) type_char(b, (char)key);
    else if (key == 8) backspace(b);
    else if (key == 16) delete_key(b);
    else if (key == 3) { int s, e; if (!shift_held && sel_range(b, &s, &e)) { b->anc = -1; b->cur = s; set_want(b); scroll_to_cursor(b); } else move_to(b, b->cur - 1, false); }
    else if (key == 4) { int s, e; if (!shift_held && sel_range(b, &s, &e)) { b->anc = -1; b->cur = e; set_want(b); scroll_to_cursor(b); } else move_to(b, b->cur + 1, false); }
    else if (key == 1) move_vert(b, -1);
    else if (key == 2) move_vert(b, 1);
    else if (key == 14) { int l = line_of(b, b->cur), f = b->ls[l] + first_nonblank(b, l); move_to(b, b->cur == f ? b->ls[l] : f, false); }
    else if (key == 15) { int l = line_of(b, b->cur); move_to(b, b->ls[l] + line_len(b, l), false); }
    else if (key == 17) move_vert(b, -(rows() - 1));
    else if (key == 18) move_vert(b, rows() - 1);
    else if (key == 27) { if (b->anc >= 0) b->anc = -1; else if (find_open) { find_open = false; } }
    else changed_view = false;
    return changed_view;
}
// once a second: open a file another app asked for
static bool code_tick(GWin* w) {
    (void)w;
    if (req[0]) { char p[128]; scpy(p, req, 128); req[0] = 0; open_path(p); return true; }
    return false;
}
static void code_init(GWin* w) {
    (void)w;
    prompt = 0; dlg = false; msg[0] = 0; drag = 0;
    if (nb == 0) new_tab();                               // the buffers stay alive when the window is closed and reopened
    if (!fat_ok()) say("No data drive: files cannot be saved");
    if (req[0]) { char p[128]; scpy(p, req, 128); req[0] = 0; open_path(p); }
}
static void code_resize(GWin*, int cw, int ch) { CW = cw; CH = ch; Buf* b = cb(); if (b) scroll_to_cursor(b); }    // the window changed size
const GApp gapp_code = { "Code", icon16_notes, 900, 560, code_init, code_draw, code_click, code_move, code_release, code_key, code_tick, 0, code_resize };
