// XIE Web page engine (see gfx_html.h). Reading order of this file:
//   1. memory + tags + the HTML tokenizer / tree builder          5. block / inline layout, tables, forms
//   2. text decoding (entities, UTF-8 -> the 8x16 font)            6. pictures
//   3. CSS parser and selector matching                            7. painting, hit testing, find
//   4. style computation
// Every function has a plain-English comment. Nothing here ever runs code from a page.
#pragma GCC optimize("Os")
#include "gfx.h"
#include "gfx_html.h"
#include "gfx_web.h"
#include "gfx_jpeg.h"
#ifdef HAVE_PNG
#include "gfx_png.h"
#endif

// ---------------------------------------------------------------- limits (the "hostile page" protection)
#define MAX_NODES   6000       // elements + text pieces
#define MAX_DEPTH   48         // nesting of open elements
#define MAX_ATTR    1000       // characters kept of one attribute value
#define MAX_ATTRS   12         // attributes kept per element
#define MAX_ITEMS   12000      // things to paint
#define MAX_LINKS   1500
#define MAX_IMGS    16
#define MAX_IMG_PX  1048576u   // one picture: 1 million pixels
#define MAX_IMG_TOT 1572864u   // all pictures of a page together
#define MAX_RULES   160
#define MAX_DECLS   1200
#define MAX_SHEETS  6          // <style> blocks + linked style sheets
#define LINK_COL    0x0000EEu
#define VISIT_COL   0x551A8Bu
#define NOCOL       0xFF000000u

// ---------------------------------------------------------------- tags
#define TAGS(X) X(html) X(head) X(body) X(title) X(style) X(script) X(link) X(meta) X(base) X(noscript) X(template) \
 X(div) X(p) X(h1) X(h2) X(h3) X(h4) X(h5) X(h6) X(ul) X(ol) X(li) X(dl) X(dt) X(dd) X(blockquote) X(pre) X(hr) X(br) X(center) \
 X(address) X(section) X(article) X(header) X(footer) X(nav) X(main) X(aside) X(figure) X(figcaption) X(fieldset) X(legend) X(form) X(details) X(summary) \
 X(table) X(thead) X(tbody) X(tfoot) X(tr) X(td) X(th) X(caption) X(colgroup) X(col) \
 X(a) X(b) X(strong) X(i) X(em) X(u) X(s) X(strike) X(small) X(big) X(code) X(kbd) X(samp) X(tt) X(cite) X(span) X(font) X(abbr) X(mark) X(sub) X(sup) X(q) X(del) X(ins) X(var) X(label) \
 X(img) X(input) X(button) X(textarea) X(select) X(option) X(optgroup) \
 X(iframe) X(object) X(embed) X(applet) X(audio) X(video) X(canvas) X(svg) X(frame) X(frameset)
#define X(n) T_##n,
enum { T_none = 0, TAGS(X) T_unknown, T_count };
#undef X
#define X(n) #n,
static const char* const tag_names[] = { "", TAGS(X) };
#undef X

// tag classes
static bool is_void(int t) { return t == T_br || t == T_hr || t == T_img || t == T_input || t == T_meta || t == T_link || t == T_base || t == T_col; }
static bool is_blocked(int t) { return t >= T_iframe && t <= T_frameset; }
static bool is_block(int t) {
    switch (t) {
        case T_none: case T_html: case T_body: case T_div: case T_p: case T_h1: case T_h2: case T_h3: case T_h4: case T_h5: case T_h6: case T_ul: case T_ol: case T_li:
        case T_dl: case T_dt: case T_dd: case T_blockquote: case T_pre: case T_hr: case T_center: case T_address: case T_section: case T_article: case T_header:
        case T_footer: case T_nav: case T_main: case T_aside: case T_figure: case T_figcaption: case T_fieldset: case T_form: case T_details: case T_summary:
        case T_table: case T_thead: case T_tbody: case T_tfoot: case T_tr: case T_td: case T_th: case T_caption: case T_noscript: case T_legend:
            return true;
    }
    return false;
}

// ---------------------------------------------------------------- data structures
struct Attr { const char* name; const char* val; Attr* next; };
struct Node { Node *parent, *first, *last, *next; Attr* attrs; const char* text; unsigned short tlen; unsigned char tag, kind; int cnt; };   // kind 0 element, 1 text
struct Decl { unsigned char prop, flag; int v; };          // one CSS declaration. v = value*100 in the unit given by flag
struct Comp { unsigned char tag, ncls; const char* id; const char* cls[2]; };       // one part of a selector: tag#id.class.class
struct Rule { Comp c[3]; unsigned char nc; unsigned short spec, d0, nd; };           // c[0] is the left-most part (the ancestor)
struct HItem { int x, y, w, h; unsigned int fg, bg; const char* s; unsigned short n, link; unsigned char type, scale, flags, b; };
struct HLink { const char* url; bool visited; };
struct HImg { unsigned int* px; int w, h; const char* url; };

enum { I_TEXT = 1, I_BOX, I_HR, I_IMG, I_FIELD };           // HItem types
enum { F_BOLD = 1, F_UL = 2, F_BG = 4, F_STRIKE = 8, F_CHECK = 16 };
enum { FD_TEXT = 0, FD_PASS, FD_BUTTON, FD_CHECK, FD_RADIO, FD_AREA, FD_SELECT };

struct HtmlPage {
    HtmlInfo info;
    const char* url;
    char* ar; unsigned int ar_n, ar_cap;                    // the arena: all nodes / strings of the page live here
    Node* doc;
    HItem* items; int nitems, cap;
    HLink* links; int nlinks;
    HImg img[MAX_IMGS]; int nimg; unsigned int img_px;
    int nfetch; unsigned int t0;      // pictures/style sheets we have TRIED to download for this page, and when the page started loading
    Rule* rules; int nrules; Decl* decls; int ndecls; int nsheets;
    bool stop;
    unsigned int text_total; int nnodes;
    char find[40]; int find_total, find_item, find_off;
};
static HtmlPage* P;                                          // the page being built (set by html_load)
bool (*html_visited_cb)(const char* url) = 0;

// ---------------------------------------------------------------- small helpers
static char lc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static bool isal(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static bool isdg(char c) { return c >= '0' && c <= '9'; }
static bool isws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static bool eq(const char* a, const char* b) { while (*a && *a == *b) { a++; b++; } return *a == *b; }
// does the text s[0..n) equal the lower-case word w?
static bool eqn(const char* s, int n, const char* w) { for (int i = 0; i < n; i++) if (!w[i] || lc(s[i]) != w[i]) return false; return !w[n]; }
static void scpy(char* d, const char* s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
// Remembers that a limit was hit (the first one wins) so the browser can tell the user.
static void limit(const char* why) { P->info.truncated = true; if (!P->info.note[0]) scpy(P->info.note, why, 64); }

// Takes n bytes (zeroed) from the page arena, or returns 0 and stops the parse when it is full.
static void* A(unsigned int n) {
    n = (n + sizeof(void*) - 1) & ~(unsigned)(sizeof(void*) - 1);
    if (P->ar_n + n > P->ar_cap) { P->stop = true; limit("page too big for memory"); return 0; }
    void* r = P->ar + P->ar_n; P->ar_n += n; return r;
}
// Copies n characters into the arena as a 0-terminated string.
static char* dup(const char* s, unsigned int n) { char* d = (char*)A(n + 1); if (d) { for (unsigned int i = 0; i < n; i++) d[i] = s[i]; d[n] = 0; } return d; }

// ---------------------------------------------------------------- text decoding: entities and UTF-8 -> the font's 256 characters
static const unsigned char L1[96] = {   // Latin-1 characters 0xA0..0xFF -> the font (CP437) code, or a plain letter
    0xFF,0xAD,0x9B,0x9C,'?',0x9D,'|',0x15,'"','c',0xA6,0xAE,0xAA,'-','R','-', 0xF8,0xF1,0xFD,'3','\'',0xE6,0x14,0xFA,',','1',0xA7,0xAF,0xAC,0xAB,'?',0xA8,
    'A','A','A','A',0x8E,0x8F,0x92,0x80,'E',0x90,'E','E','I','I','I','I', 'D',0xA5,'O','O','O','O',0x99,'x','O','U','U','U',0x9A,'Y','P',0xE1,
    0x85,0xA0,0x83,'a',0x84,0x86,0x91,0x87,0x8A,0x82,0x88,0x89,0x8D,0xA1,0x8C,0x8B, 'd',0xA4,0x95,0xA2,0x93,'o',0x94,0xF6,'o',0x97,0xA3,0x96,0x81,'y','p',0x98 };
struct Ent { const char* n; unsigned short cp; };
static const Ent ents[] = { {"amp",38},{"lt",60},{"gt",62},{"quot",34},{"apos",39},{"nbsp",0xA0},{"copy",0xA9},{"reg",0xAE},{"hellip",0x2026},{"mdash",0x2014},{"ndash",0x2013},
    {"laquo",0xAB},{"raquo",0xBB},{"bull",0x2022},{"middot",0xB7},{"trade",0x2122},{"deg",0xB0},{"plusmn",0xB1},{"times",0xD7},{"divide",0xF7},{"euro",0x20AC},{"pound",0xA3},
    {"yen",0xA5},{"cent",0xA2},{"sect",0xA7},{"para",0xB6},{"larr",0x2190},{"rarr",0x2192},{"uarr",0x2191},{"darr",0x2193},{"lsquo",0x2018},{"rsquo",0x2019},{"ldquo",0x201C},
    {"rdquo",0x201D},{"iexcl",0xA1},{"iquest",0xBF},{"eacute",0xE9},{"egrave",0xE8},{"aacute",0xE1},{"ntilde",0xF1},{"uuml",0xFC},{"ouml",0xF6},{"auml",0xE4},{"szlig",0xDF},{"shy",0xAD} };

// Writes the font character(s) for Unicode value cp into out (at most room bytes) and returns how many. Unknown characters give "?".
static int emit_cp(unsigned int cp, char* out, int room) {
    if (cp == 0 || (cp >= 0x200B && cp <= 0x200F) || cp == 0xFEFF || cp == 0xAD) return 0;
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp == 0xA9 && room >= 3) { out[0] = '('; out[1] = 'c'; out[2] = ')'; return 3; }
    if (cp == 0xAE && room >= 3) { out[0] = '('; out[1] = 'R'; out[2] = ')'; return 3; }
    if (cp == 0x2026 && room >= 3) { out[0] = out[1] = out[2] = '.'; return 3; }
    if (cp == 0x2122 && room >= 2) { out[0] = 'T'; out[1] = 'M'; return 2; }
    char c = '?';
    if (cp >= 0xA0 && cp <= 0xFF) c = (char)L1[cp - 0xA0];
    else if (cp == 0x2013 || cp == 0x2014 || cp == 0x2212) c = '-';
    else if (cp == 0x2018 || cp == 0x2019) c = '\'';
    else if (cp == 0x201C || cp == 0x201D) c = '"';
    else if (cp == 0x2022 || cp == 0x25CF) c = 7;
    else if (cp == 0x20AC) c = 'E';
    else if (cp >= 0x2190 && cp <= 0x2193) c = (char)(cp == 0x2190 ? 0x1B : cp == 0x2191 ? 0x18 : cp == 0x2192 ? 0x1A : 0x19);
    out[0] = c; return 1;
}
// Decodes raw page text s[0..n) into d (room for n+1 bytes; the result is never longer than the input).
// mode 0: collapse white space to single spaces (normal text). mode 1: keep line breaks (pre). mode 2: attribute (keep as is).
static unsigned int decode_text(const char* s, unsigned int n, char* d, int mode) {
    unsigned int o = 0, i = 0; bool sp = false;
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        if (c == '&') {                                                        // a character reference: &name; &#123; &#x7B;
            unsigned int k = i + 1; unsigned int cp = 0; bool ok = false;
            if (k < n && s[k] == '#') {
                k++; bool hex = (k < n && (s[k] == 'x' || s[k] == 'X')); if (hex) k++;
                unsigned int st = k;
                while (k < n && k - st < 8 && (isdg(s[k]) || (hex && ((lc(s[k]) >= 'a' && lc(s[k]) <= 'f'))))) { cp = cp * (hex ? 16 : 10) + (unsigned)(isdg(s[k]) ? s[k] - '0' : lc(s[k]) - 'a' + 10); k++; }
                ok = k > st && k < n && s[k] == ';' && cp <= 0x10FFFF;
            } else {
                unsigned int st = k;
                while (k < n && k - st < 10 && isal(s[k])) k++;
                if (k < n && s[k] == ';' && k > st) for (unsigned int e = 0; e < sizeof(ents) / sizeof(ents[0]); e++) if (eqn(s + st, (int)(k - st), ents[e].n)) { cp = ents[e].cp; ok = true; break; }
            }
            if (ok) {
                unsigned int used = k + 1 - i;
                if (cp == 0xA0) { d[o++] = (char)0xFF; sp = false; }
                else if (cp == ' ' || cp == '\n' || cp == '\t') { if (mode != 0 || !sp) d[o++] = ' '; sp = (mode == 0); }
                else { o += (unsigned)emit_cp(cp, d + o, (int)used); sp = false; }
                i += used; continue;
            }
        }
        if (c >= 0xC0) {                                                       // UTF-8: 2, 3 or 4 byte character
            int l = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2; unsigned int cp = c & (0xFF >> (l + 1)); bool good = i + (unsigned)l <= n;
            for (int k = 1; good && k < l; k++) { unsigned char t = (unsigned char)s[i + (unsigned)k]; if ((t & 0xC0) != 0x80) good = false; else cp = (cp << 6) | (t & 0x3F); }
            if (!good) { d[o++] = '?'; i++; sp = false; continue; }
            if (cp == 0xA0) d[o++] = (char)0xFF; else o += (unsigned)emit_cp(cp, d + o, l);
            i += (unsigned)l; sp = false; continue;
        }
        i++;
        if (c >= 0x80) { d[o++] = '?'; sp = false; continue; }                  // stray byte
        if (isws((char)c)) {
            if (mode == 0) { if (!sp) d[o++] = ' '; sp = true; }
            else if (mode == 1) { if (c == '\n') d[o++] = '\n'; else if (c == '\t') d[o++] = ' '; else if (c == ' ') d[o++] = ' '; }
            else d[o++] = ' ';
            continue;
        }
        if (c < 0x20 || c == 0x7f) continue;                                    // control characters are dropped
        d[o++] = (char)c; sp = false;
    }
    d[o] = 0;
    return o;
}

// ---------------------------------------------------------------- nodes and attributes
// Makes a new node (element or text) in the arena and counts it against the limit.
static Node* new_node(int kind, int tag) {
    if (P->nnodes >= MAX_NODES) { P->stop = true; limit("too many elements"); return 0; }
    Node* n = (Node*)A(sizeof(Node));
    if (!n) return 0;
    n->kind = (unsigned char)kind; n->tag = (unsigned char)tag; P->nnodes++;
    return n;
}
// Adds child c as the last child of p.
static void append(Node* p, Node* c) { c->parent = p; if (p->last) p->last->next = c; else p->first = c; p->last = c; }
// Value of attribute name (lower case), or 0.
static const char* attr(const Node* n, const char* name) { for (Attr* a = n->attrs; a; a = a->next) if (eq(a->name, name)) return a->val; return 0; }
// Number in a text like "12px", "50%" (digits only). Returns -1 if there is none. *pct is set when a % follows.
static int num_of(const char* s, bool* pct) {
    if (pct) *pct = false;
    if (!s) return -1;
    while (isws(*s)) s++;
    if (!isdg(*s)) return -1;
    int v = 0; while (isdg(*s)) { if (v < 100000) v = v * 10 + (*s - '0'); s++; }
    if (pct && *s == '%') *pct = true;
    return v;
}
// Is this attribute worth keeping? (Everything else is thrown away at once.)
static bool want_attr(const char* n) {
    static const char* const w[] = { "id", "class", "style", "href", "src", "alt", "width", "height", "colspan", "type", "value", "name", "size", "border", "bgcolor",
                                     "color", "text", "align", "rel", "checked", "placeholder", "cols", "rows", "http-equiv" };
    for (unsigned i = 0; i < sizeof(w) / sizeof(w[0]); i++) if (eq(n, w[i])) return true;
    return false;
}

// ---------------------------------------------------------------- CSS
enum { P_COLOR = 1, P_BG, P_FS, P_BOLD, P_ALIGN, P_MT, P_MR, P_MB, P_ML, P_PT, P_PR, P_PB, P_PL, P_BT, P_BR, P_BB, P_BL, P_BCOL, P_DISP, P_WIDTH, P_MAXW, P_UL, P_PRE, P_LSNONE };
enum { U_PX = 0, U_PCT = 1, U_AUTO = 2, U_EM = 4 };
enum { D_INLINE = 0, D_BLOCK = 1, D_NONE = 2, D_LI = 3 };
struct Style {
    unsigned int fg, bg, ibg, bc;            // text colour, box background (NOCOL = none), background behind inline text, border colour
    int fs, w, maxw;                         // font size px, width (-1 auto), max width (-1 none)
    short m[4], p[4];                        // margins and paddings: top right bottom left
    unsigned char b[4];                      // border widths: top right bottom left
    unsigned char bold, ul, align, disp, pre, lsnone, wpct, maxpct, mal, mar, bcset;
};

// Colour names we know (the usual 40 or so are enough for real pages)
static const char cnames[] = "black\0white\0red\0green\0blue\0yellow\0gray\0grey\0silver\0maroon\0navy\0purple\0teal\0olive\0lime\0aqua\0cyan\0fuchsia\0magenta\0orange\0brown\0pink\0gold\0darkred\0darkgreen\0darkblue\0lightgray\0lightgrey\0lightblue\0whitesmoke\0crimson\0steelblue\0coral\0tomato\0";
static const unsigned int ccols[] = { 0x000000,0xFFFFFF,0xFF0000,0x008000,0x0000FF,0xFFFF00,0x808080,0x808080,0xC0C0C0,0x800000,0x000080,0x800080,0x008080,0x808000,0x00FF00,0x00FFFF,0x00FFFF,0xFF00FF,0xFF00FF,0xFFA500,0xA52A2A,0xFFC0CB,0xFFD700,0x8B0000,0x006400,0x00008B,0xD3D3D3,0xD3D3D3,0xADD8E6,0xF5F5F5,0xDC143C,0x4682B4,0xFF7F50,0xFF6347 };
static int hexv(char c) { return isdg(c) ? c - '0' : (lc(c) >= 'a' && lc(c) <= 'f') ? lc(c) - 'a' + 10 : -1; }
// Reads a CSS colour from s[0..n): #rgb, #rrggbb, rgb(r,g,b) or a name. Returns false if it is not a colour; *c = NOCOL for "transparent".
static bool parse_color(const char* s, int n, unsigned int* c) {
    while (n > 0 && isws(*s)) { s++; n--; }
    while (n > 0 && isws(s[n - 1])) n--;
    if (n <= 0) return false;
    if (s[0] == '#') {
        int v[8]; if (n != 4 && n != 7) return false;
        for (int i = 1; i < n; i++) { v[i] = hexv(s[i]); if (v[i] < 0) return false; }
        if (n == 4) *c = (unsigned)((v[1] * 17) << 16 | (v[2] * 17) << 8 | (v[3] * 17));
        else *c = (unsigned)(((v[1] * 16 + v[2]) << 16) | ((v[3] * 16 + v[4]) << 8) | (v[5] * 16 + v[6]));
        return true;
    }
    if (n > 4 && lc(s[0]) == 'r' && lc(s[1]) == 'g' && lc(s[2]) == 'b' && (s[3] == '(' || (lc(s[3]) == 'a' && s[4] == '('))) {
        int i = 3; while (i < n && s[i] != '(') i++;
        i++; unsigned int r[3] = {0, 0, 0};
        for (int k = 0; k < 3; k++) { while (i < n && isws(s[i])) i++; int v = 0; if (i >= n || !isdg(s[i])) return false; while (i < n && isdg(s[i])) { v = v * 10 + (s[i] - '0'); if (v > 999) v = 999; i++; } if (i < n && s[i] == '%') { v = v * 255 / 100; i++; } r[k] = (unsigned)(v > 255 ? 255 : v); while (i < n && (isws(s[i]) || s[i] == ',' || s[i] == '/')) i++; }
        *c = (r[0] << 16) | (r[1] << 8) | r[2]; return true;
    }
    if (eqn(s, n, "transparent")) { *c = NOCOL; return true; }
    const char* nm = cnames;
    for (unsigned k = 0; k < sizeof(ccols) / sizeof(ccols[0]); k++) { if (eqn(s, n, nm)) { *c = ccols[k]; return true; } nm += slen(nm) + 1; }
    return false;
}
// Reads a length like 12px, 1.5em, 50%, 10pt or "auto" from s[0..n). Fills *v (value*100) and *u (unit). Returns false if it is not a length.
static bool parse_len(const char* s, int n, int* v, int* u) {
    while (n > 0 && isws(*s)) { s++; n--; }
    while (n > 0 && isws(s[n - 1])) n--;
    if (n <= 0) return false;
    if (eqn(s, n, "auto")) { *v = 0; *u = U_AUTO; return true; }
    int i = 0, sign = 1; if (s[0] == '-') { sign = -1; i++; } else if (s[0] == '+') i++;
    if (i >= n || !(isdg(s[i]) || s[i] == '.')) return false;
    int whole = 0, frac = 0, fd = 0;
    while (i < n && isdg(s[i])) { if (whole < 100000) whole = whole * 10 + (s[i] - '0'); i++; }
    if (i < n && s[i] == '.') { i++; while (i < n && isdg(s[i])) { if (fd < 2) { frac = frac * 10 + (s[i] - '0'); fd++; } i++; } }
    while (fd < 2) { frac *= 10; fd++; }
    int val = whole * 100 + frac;
    int rest = n - i;
    if (rest == 0) { if (val != 0) { /* unit-less numbers are treated as px (quirks mode) */ } *u = U_PX; }
    else if (eqn(s + i, rest, "px")) *u = U_PX;
    else if (eqn(s + i, rest, "%")) *u = U_PCT;
    else if (eqn(s + i, rest, "em") || eqn(s + i, rest, "rem")) *u = U_EM;
    else if (eqn(s + i, rest, "pt")) { *u = U_PX; val = val * 4 / 3; }
    else return false;
    *v = val * sign; return true;
}
// Adds one declaration to out[*n] (if there is room).
static void put_decl(Decl* out, int* n, int max, int prop, int v, int flag) { if (*n < max) { out[*n].prop = (unsigned char)prop; out[*n].v = v; out[*n].flag = (unsigned char)flag; (*n)++; } }
// Finds the next word in s[*i..n): words are separated by spaces, but "rgb(1, 2, 3)" counts as one word.
static bool next_word(const char* s, int n, int* i, int* ws, int* we) {
    while (*i < n && isws(s[*i])) (*i)++;
    if (*i >= n) return false;
    *ws = *i; int depth = 0;
    while (*i < n && (depth > 0 || !isws(s[*i]))) { if (s[*i] == '(') depth++; else if (s[*i] == ')' && depth > 0) depth--; (*i)++; }
    *we = *i; return true;
}
// Turns one "property: value" pair into declarations (shorthands like margin and border become several).
static void one_decl(const char* pr, int pn, const char* v, int vn, Decl* out, int* n, int max) {
    while (vn > 0 && isws(v[vn - 1])) vn--;
    if (vn >= 10 && eqn(v + vn - 10, 10, "!important")) vn -= 10;
    while (vn > 0 && isws(v[vn - 1])) vn--;
    int a, b, i = 0, vv, u; unsigned int col;
    if (eqn(pr, pn, "color")) { if (parse_color(v, vn, &col)) put_decl(out, n, max, P_COLOR, (int)col, 0); }
    else if (eqn(pr, pn, "background-color") || eqn(pr, pn, "background")) {
        while (next_word(v, vn, &i, &a, &b)) if (parse_color(v + a, b - a, &col)) { put_decl(out, n, max, P_BG, (int)col, 0); break; }
    }
    else if (eqn(pr, pn, "font-size")) {
        static const char* const kw[] = { "xx-small", "x-small", "small", "medium", "large", "x-large", "xx-large", "larger", "smaller" };
        static const int kv[] = { 9, 10, 13, 16, 18, 24, 32, 20, 13 };
        bool done = false;
        for (int k = 0; k < 9; k++) if (eqn(v, vn, kw[k])) { put_decl(out, n, max, P_FS, kv[k] * 100, 0); done = true; }
        if (!done && parse_len(v, vn, &vv, &u) && u != U_AUTO) put_decl(out, n, max, P_FS, vv, u);
    }
    else if (eqn(pr, pn, "font-weight")) { bool bd = eqn(v, vn, "bold") || eqn(v, vn, "bolder") || (vn == 3 && isdg(v[0]) && v[0] >= '6'); put_decl(out, n, max, P_BOLD, bd ? 1 : 0, 0); }
    else if (eqn(pr, pn, "text-align")) put_decl(out, n, max, P_ALIGN, eqn(v, vn, "center") ? 1 : eqn(v, vn, "right") ? 2 : 0, 0);
    else if (eqn(pr, pn, "display")) put_decl(out, n, max, P_DISP, eqn(v, vn, "none") ? D_NONE : eqn(v, vn, "inline") || eqn(v, vn, "inline-block") ? D_INLINE : eqn(v, vn, "list-item") ? D_LI : D_BLOCK, 0);
    else if (eqn(pr, pn, "visibility")) { if (eqn(v, vn, "hidden")) put_decl(out, n, max, P_DISP, D_NONE, 0); }
    else if (eqn(pr, pn, "width") || eqn(pr, pn, "max-width")) { if (parse_len(v, vn, &vv, &u)) put_decl(out, n, max, eqn(pr, pn, "width") ? P_WIDTH : P_MAXW, vv, u); }
    else if (eqn(pr, pn, "text-decoration")) put_decl(out, n, max, P_UL, eqn(v, vn, "none") ? 0 : eqn(v, vn, "underline") ? 1 : eqn(v, vn, "line-through") ? 2 : 0, 0);
    else if (eqn(pr, pn, "white-space")) put_decl(out, n, max, P_PRE, eqn(v, vn, "pre") || eqn(v, vn, "pre-wrap") ? 1 : 0, 0);
    else if (eqn(pr, pn, "list-style") || eqn(pr, pn, "list-style-type")) put_decl(out, n, max, P_LSNONE, (vn >= 4 && eqn(v, 4, "none")) ? 1 : 0, 0);
    else if (pn >= 6 && (eqn(pr, 6, "margin") || eqn(pr, 7, "padding"))) {   // margin, padding and the -top/-right/-bottom/-left forms
        bool mg = pr[0] == 'm'; int base = mg ? P_MT : P_PT, side = -1, pl = mg ? 6 : 7;
        if (pn > pl + 1) { const char* sn = pr + pl + 1; int sl = pn - pl - 1; side = eqn(sn, sl, "top") ? 0 : eqn(sn, sl, "right") ? 1 : eqn(sn, sl, "bottom") ? 2 : eqn(sn, sl, "left") ? 3 : -2; }
        if (side == -2) return;
        int vals[4], uts[4], cnt = 0;
        while (cnt < 4 && next_word(v, vn, &i, &a, &b)) { if (!parse_len(v + a, b - a, &vals[cnt], &uts[cnt])) return; cnt++; }
        if (cnt == 0) return;
        if (side >= 0) put_decl(out, n, max, base + side, vals[0], uts[0]);
        else for (int k = 0; k < 4; k++) { int j = cnt == 1 ? 0 : cnt == 2 ? (k & 1) : cnt == 3 ? (k == 3 ? 1 : k) : k; put_decl(out, n, max, base + k, vals[j], uts[j]); }
    }
    else if (pn >= 6 && eqn(pr, 6, "border")) {                                // border, border-top ..., border-width, border-color, border-style
        int side = -1;
        if (pn > 6) { const char* sn = pr + 7; int sl = pn - 7; side = eqn(sn, sl, "top") ? 0 : eqn(sn, sl, "right") ? 1 : eqn(sn, sl, "bottom") ? 2 : eqn(sn, sl, "left") ? 3 : eqn(sn, sl, "width") || eqn(sn, sl, "color") || eqn(sn, sl, "style") ? -1 : -2; }
        if (side == -2) return;
        bool onlycol = pn > 6 && eqn(pr + 7, pn - 7, "color"), onlystyle = pn > 6 && eqn(pr + 7, pn - 7, "style"), onlywid = pn > 6 && eqn(pr + 7, pn - 7, "width");
        int w = -1; bool none = false, havecol = false;
        while (next_word(v, vn, &i, &a, &b)) {
            if (!onlycol && !onlystyle && parse_len(v + a, b - a, &vv, &u) && u == U_PX) w = vv / 100;
            else if (!onlywid && !onlystyle && parse_color(v + a, b - a, &col)) { put_decl(out, n, max, P_BCOL, (int)col, 0); havecol = true; }
            else if (!onlywid && !onlycol && (eqn(v + a, b - a, "none") || eqn(v + a, b - a, "hidden"))) none = true;
            else if (!onlywid && !onlycol && eqn(v + a, b - a, "thin")) w = 1; else if (eqn(v + a, b - a, "medium")) w = 3; else if (eqn(v + a, b - a, "thick")) w = 5;
        }
        (void)havecol;
        if (onlycol) return;
        if (none) w = 0; else if (w < 0 && !onlywid && !onlystyle) w = 3;     // "border: solid red" = medium width
        if (w < 0) return;
        if (w > 12) w = 12;
        if (side >= 0) put_decl(out, n, max, P_BT + side, w, 0); else for (int k = 0; k < 4; k++) put_decl(out, n, max, P_BT + k, w, 0);
    }
}
// Parses "a: b; c: d" (a style attribute or the inside of a { } block) into declarations. Returns how many were stored.
static int parse_decls(const char* s, int n, Decl* out, int max) {
    int cnt = 0, i = 0;
    while (i < n && cnt < max) {
        while (i < n && (isws(s[i]) || s[i] == ';')) i++;
        int ps = i; while (i < n && s[i] != ':' && s[i] != ';') i++;
        if (i >= n || s[i] != ':') { continue; }
        int pe = i; while (pe > ps && isws(s[pe - 1])) pe--;
        i++; int vs = i; int depth = 0;
        while (i < n && (depth > 0 || s[i] != ';')) { if (s[i] == '(') depth++; else if (s[i] == ')' && depth > 0) depth--; i++; }
        while (vs < i && isws(s[vs])) vs++;
        if (pe - ps > 0 && pe - ps < 30) one_decl(s + ps, pe - ps, s + vs, i - vs, out, &cnt, max);
    }
    return cnt;
}
// Reads one selector like "div.note a" into a rule (up to 3 parts). Returns false for selectors we do not support (a:hover, [attr], ...).
static bool parse_selector(const char* s, int n, Rule* r) {
    r->nc = 0; r->spec = 0;
    int i = 0;
    while (i < n) {
        while (i < n && (isws(s[i]) || s[i] == '>' || s[i] == '+' || s[i] == '~')) i++;
        if (i >= n) break;
        if (r->nc >= 3) return false;
        Comp* c = &r->c[r->nc]; c->tag = 0; c->ncls = 0; c->id = 0;
        bool any = false;
        while (i < n && !isws(s[i]) && s[i] != '>' && s[i] != '+' && s[i] != '~') {
            char ch = s[i];
            if (ch == '*') { i++; any = true; continue; }
            if (ch == '#' || ch == '.' || isal(ch)) {
                int st = i + (isal(ch) ? 0 : 1); int e = st;
                while (e < n && (isal(s[e]) || isdg(s[e]) || s[e] == '-' || s[e] == '_')) e++;
                if (e == st) return false;
                if (isal(ch)) { char nm[16]; int l = e - st; if (l > 15) return false; for (int k = 0; k < l; k++) nm[k] = lc(s[st + k]); nm[l] = 0; int t = 0; for (int k = 1; k < T_unknown; k++) if (eq(nm, tag_names[k])) t = k; if (!t) return false; c->tag = (unsigned char)t; r->spec = (unsigned short)(r->spec + 1); }
                else if (ch == '#') { c->id = dup(s + st, (unsigned)(e - st)); r->spec = (unsigned short)(r->spec + 100); if (!c->id) return false; }
                else { if (c->ncls >= 2) return false; c->cls[c->ncls] = dup(s + st, (unsigned)(e - st)); if (!c->cls[c->ncls]) return false; c->ncls++; r->spec = (unsigned short)(r->spec + 10); }
                i = e; any = true; continue;
            }
            return false;                                                      // : [ , etc.
        }
        if (!any) return false;
        r->nc++;
    }
    return r->nc > 0;
}
// Parses a style sheet text and adds its rules to the page. @media, @import and friends are skipped; url() is never followed.
static void css_parse(const char* s, int n) {
    if (P->nsheets >= MAX_SHEETS) { limit("too many style sheets"); return; }
    P->nsheets++;
    int i = 0;
    while (i < n) {
        while (i < n && isws(s[i])) i++;
        if (i >= n) break;
        if (s[i] == '<' && i + 3 < n && s[i + 1] == '!' && s[i + 2] == '-' && s[i + 3] == '-') { i += 4; continue; }          // <!-- and --> around old style blocks
        if (s[i] == '-' && i + 2 < n && s[i + 1] == '-' && s[i + 2] == '>') { i += 3; continue; }
        if (s[i] == '/' && i + 1 < n && s[i + 1] == '*') { i += 2; while (i + 1 < n && !(s[i] == '*' && s[i + 1] == '/')) i++; i += 2; continue; }
        if (s[i] == '@') { int depth = 0; while (i < n) { if (s[i] == '{') depth++; else if (s[i] == '}') { depth--; if (depth <= 0) { i++; break; } } else if (s[i] == ';' && depth == 0) { i++; break; } i++; } continue; }
        int ss = i; while (i < n && s[i] != '{') i++;
        if (i >= n) break;
        int se = i; i++; int bs = i; while (i < n && s[i] != '}') i++;
        int be = i; i++;
        Decl tmp[24]; int nd = parse_decls(s + bs, be - bs, tmp, 24);
        if (P->ndecls + nd > MAX_DECLS) { limit("too many style rules"); return; }
        int d0 = P->ndecls; for (int k = 0; k < nd; k++) P->decls[P->ndecls++] = tmp[k];
        int a = ss;
        while (a < se) {                                                       // the comma separated selectors
            int e = a; while (e < se && s[e] != ',') e++;
            if (P->nrules >= MAX_RULES) { limit("too many style rules"); return; }
            Rule* r = &P->rules[P->nrules];
            if (nd > 0 && parse_selector(s + a, e - a, r)) { r->d0 = (unsigned short)d0; r->nd = (unsigned short)nd; P->nrules++; }
            a = e + 1;
        }
    }
}
// Does element n have the class cl?
static bool has_class(const Node* n, const char* cl) {
    const char* c = attr(n, "class"); if (!c) return false;
    int l = slen(cl);
    while (*c) {
        while (isws(*c)) c++;
        int k = 0; while (c[k] && !isws(c[k])) k++;
        if (k == l) { int j = 0; while (j < l && c[j] == cl[j]) j++; if (j == l) return true; }
        c += k;
    }
    return false;
}
// Does the node match one part (tag#id.class) of a selector?
static bool match_comp(const Node* n, const Comp* c) {
    if (c->tag && n->tag != c->tag) return false;
    if (c->id) { const char* i = attr(n, "id"); if (!i || !eq(i, c->id)) return false; }
    for (int k = 0; k < c->ncls; k++) if (!has_class(n, c->cls[k])) return false;
    return true;
}
// Does the whole selector match? The last part must match the node, the earlier parts some ancestors (in order).
static bool match_rule(const Node* n, const Rule* r) {
    if (!match_comp(n, &r->c[r->nc - 1])) return false;
    const Node* a = n->parent;
    for (int k = r->nc - 2; k >= 0; k--) {
        while (a && !match_comp(a, &r->c[k])) a = a->parent;
        if (!a) return false;
        a = a->parent;
    }
    return true;
}

// ---------------------------------------------------------------- style computation
// Changes the style s for one declaration. ps is the parent's style (em units are relative to it for font-size, to s otherwise).
static void apply_decl(Style* s, const Style* ps, const Decl* d) {
    int px = d->flag == U_EM ? d->v * (d->flag == U_EM && d->prop == P_FS ? (ps ? ps->fs : 16) : s->fs) / 10000 : d->flag == U_PCT ? d->v / 100 : d->v / 100;
    if (d->prop >= P_MT && d->prop <= P_PL) {
        int k = (d->prop - P_MT) & 3; bool mg = d->prop <= P_ML;
        if (d->flag == U_AUTO) { if (mg && k == 1) s->mar = 1; if (mg && k == 3) s->mal = 1; return; }
        if (d->flag == U_PCT) px = HTML_W * d->v / 10000;
        if (px < -200) px = -200; if (px > 400) px = 400;
        if (mg) { s->m[k] = (short)px; if (k == 1) s->mar = 0; if (k == 3) s->mal = 0; } else s->p[k] = (short)(px < 0 ? 0 : px);
        return;
    }
    switch (d->prop) {
        case P_COLOR: s->fg = (unsigned)d->v; break;
        case P_BG: s->bg = (unsigned)d->v; break;
        case P_FS: if (d->flag == U_PCT) px = (ps ? ps->fs : 16) * d->v / 10000; if (px < 6) px = 6; if (px > 96) px = 96; s->fs = px; break;
        case P_BOLD: s->bold = (unsigned char)d->v; break;
        case P_ALIGN: s->align = (unsigned char)d->v; break;
        case P_BT: case P_BR: case P_BB: case P_BL: s->b[d->prop - P_BT] = (unsigned char)d->v; break;
        case P_BCOL: s->bc = (unsigned)d->v; s->bcset = 1; break;
        case P_DISP: s->disp = (unsigned char)d->v; break;
        case P_WIDTH: if (d->flag == U_AUTO) s->w = -1; else { s->w = d->flag == U_PCT ? d->v / 100 : px; s->wpct = d->flag == U_PCT; } break;
        case P_MAXW: if (d->flag == U_AUTO) s->maxw = -1; else { s->maxw = d->flag == U_PCT ? d->v / 100 : px; s->maxpct = d->flag == U_PCT; } break;
        case P_UL: s->ul = (unsigned char)d->v; break;
        case P_PRE: s->pre = (unsigned char)d->v; break;
        case P_LSNONE: s->lsnone = (unsigned char)d->v; break;
    }
}
static int tbl_border = 0;      // set while a table with a border is laid out (cells get a 1px border)

// Works out the style of element n from its parent's style: browser defaults for the tag, old-style attributes (bgcolor ...),
// the style sheets (in order of specificity) and finally the style="" attribute.
static void compute_style(const Node* n, const Style* ps, Style* s) {
    int i; bool pct;
    if (ps) { s->fg = ps->fg; s->fs = ps->fs; s->bold = ps->bold; s->ul = ps->ul; s->align = ps->align; s->pre = ps->pre; s->lsnone = ps->lsnone; s->ibg = ps->ibg; }
    else { s->fg = 0x101010; s->fs = 16; s->bold = 0; s->ul = 0; s->align = 0; s->pre = 0; s->lsnone = 0; s->ibg = NOCOL; }
    s->bg = NOCOL; s->bc = 0; s->bcset = 0; s->w = s->maxw = -1; s->wpct = s->maxpct = 0; s->mal = s->mar = 0;
    for (i = 0; i < 4; i++) { s->m[i] = 0; s->p[i] = 0; s->b[i] = 0; }
    int t = n->tag;
    s->disp = is_block(t) ? D_BLOCK : D_INLINE;
    switch (t) {
        case T_head: case T_title: case T_style: case T_script: case T_link: case T_meta: case T_base: case T_template: case T_option: case T_optgroup: case T_col: case T_colgroup: s->disp = D_NONE; break;
        case T_body: s->m[0] = s->m[1] = s->m[2] = s->m[3] = 8; break;
        case T_p: case T_dl: s->m[0] = s->m[2] = 16; break;
        case T_h1: s->fs = 32; s->bold = 1; s->m[0] = s->m[2] = 21; break;
        case T_h2: s->fs = 24; s->bold = 1; s->m[0] = s->m[2] = 20; break;
        case T_h3: s->fs = 19; s->bold = 1; s->m[0] = s->m[2] = 19; break;
        case T_h4: s->bold = 1; s->m[0] = s->m[2] = 21; break;
        case T_h5: case T_h6: s->bold = 1; s->m[0] = s->m[2] = 22; break;
        case T_blockquote: s->m[0] = s->m[2] = 14; s->m[3] = 24; s->p[3] = 10; s->b[3] = 3; s->bc = 0xB0B8C8; s->bcset = 1; break;
        case T_ul: case T_ol: s->m[0] = s->m[2] = (n->parent && n->parent->tag == T_li) ? 0 : 14; s->p[3] = 32; break;
        case T_li: s->disp = D_LI; break;
        case T_dd: s->m[3] = 32; break;
        case T_pre: s->pre = 1; s->m[0] = s->m[2] = 14; s->p[0] = s->p[1] = s->p[2] = s->p[3] = 6; s->bg = 0xF2F4F7; break;
        case T_center: s->align = 1; break;
        case T_a: if (attr(n, "href")) { s->fg = LINK_COL; s->ul = 1; } break;
        case T_b: case T_strong: case T_legend: case T_summary: s->bold = 1; break;
        case T_u: case T_ins: s->ul = 1; break;
        case T_s: case T_strike: case T_del: s->ul = 2; break;
        case T_mark: s->ibg = 0xFFEE55; break;
        case T_code: case T_kbd: case T_samp: case T_tt: if (!s->pre) s->ibg = 0xECEFF3; break;
        case T_small: s->fg = gfx_mix(s->fg, 0xFFFFFF, 60); break;
        case T_td: case T_th: s->bold = (t == T_th) ? 1 : s->bold; s->p[0] = s->p[1] = s->p[2] = s->p[3] = 4; if (tbl_border) { s->b[0] = s->b[1] = s->b[2] = s->b[3] = 1; s->bc = 0x808080; s->bcset = 1; } if (t == T_th) s->align = 1; break;
    }
    if (t == T_fieldset) { s->m[0] = s->m[2] = 10; s->b[0] = s->b[1] = s->b[2] = s->b[3] = 1; s->bc = 0x909090; s->bcset = 1; s->p[0] = s->p[1] = s->p[2] = s->p[3] = 8; }
    if (t == T_h1 || t == T_h2 || t == T_h3 || t == T_h4 || t == T_h5 || t == T_h6) { const char* a = attr(n, "align"); if (a) s->align = eqn(a, slen(a), "center") ? 1 : eqn(a, slen(a), "right") ? 2 : 0; }
    // old attributes
    const char* a;
    if ((a = attr(n, "align")) && (is_block(t) || t == T_img)) { if (eqn(a, slen(a), "center")) s->align = 1; else if (eqn(a, slen(a), "right")) s->align = 2; else if (eqn(a, slen(a), "left")) s->align = 0; }
    unsigned int col;
    if ((a = attr(n, "bgcolor")) && parse_color(a, slen(a), &col)) s->bg = col;
    if ((a = attr(n, "color")) && t == T_font && parse_color(a, slen(a), &col)) s->fg = col;
    if ((a = attr(n, "text")) && t == T_body && parse_color(a, slen(a), &col)) s->fg = col;
    if (t == T_font && (a = attr(n, "size"))) { int v = num_of(a, 0); if (v >= 5) s->fs = 24; else if (v >= 1 && v <= 2) s->fs = 13; }
    if ((a = attr(n, "width")) && (t == T_table || t == T_td || t == T_th || t == T_hr)) { int v = num_of(a, &pct); if (v >= 0) { s->w = v; s->wpct = pct; } }
    // style sheets: collect matching rules, apply from least to most specific (later rules win on a tie)
    if (P->nrules) {
        unsigned short order[24]; int nm = 0;
        for (int r = 0; r < P->nrules && nm < 24; r++) if (match_rule(n, &P->rules[r])) { int k = nm++; while (k > 0 && P->rules[order[k - 1]].spec > P->rules[r].spec) { order[k] = order[k - 1]; k--; } order[k] = (unsigned short)r; }
        for (int k = 0; k < nm; k++) { const Rule* r = &P->rules[order[k]]; for (int d = 0; d < r->nd; d++) apply_decl(s, ps, &P->decls[r->d0 + d]); }
    }
    if ((a = attr(n, "style"))) { Decl tmp[24]; int nd = parse_decls(a, slen(a), tmp, 24); for (int d = 0; d < nd; d++) apply_decl(s, ps, &tmp[d]); }
    if (s->disp == D_INLINE && s->bg != NOCOL) { s->ibg = s->bg; s->bg = NOCOL; }      // an inline element's background is painted behind its text
    else if (s->disp != D_INLINE) s->ibg = NOCOL;
}

// ---------------------------------------------------------------- the HTML tokenizer + tree builder
static Node* stk[MAX_DEPTH + 4];     // open elements
static int sp;                       // stk[0..sp] are open; stk[0] is the document

// Closes the nearest open element with tag a, b or c (0 = unused) unless a boundary element (bound1/bound2) comes first.
static void close_nearest(int a, int b, int c, int bound1, int bound2) {
    for (int k = sp; k >= 1; k--) {
        int g = stk[k]->tag;
        if (g == bound1 || g == bound2) return;
        if (g == a || g == b || g == c) { sp = k - 1; return; }
    }
}
// Closes elements that the new tag t ends by itself ("<p>one<p>two", "<li>", "<td>" ... the forgiving part of HTML).
static void implied_close(int t) {
    if (stk[sp]->tag == T_p && is_block(t)) sp--;                               // a block ends an open paragraph
    switch (t) {
        case T_li: close_nearest(T_li, 0, 0, T_ul, T_ol); break;
        case T_dt: case T_dd: close_nearest(T_dt, T_dd, 0, T_dl, 0); break;
        case T_td: case T_th: close_nearest(T_td, T_th, 0, T_tr, T_table); break;
        case T_tr: close_nearest(T_tr, 0, 0, T_table, 0); break;
        case T_thead: case T_tbody: case T_tfoot: close_nearest(T_tbody, T_thead, T_tfoot, T_table, 0); close_nearest(T_tr, 0, 0, T_table, 0); break;
        case T_option: close_nearest(T_option, 0, 0, T_select, 0); break;
    }
}
// A closing tag: pops the matching open element (and everything inside it). Unmatched closing tags are ignored.
static void end_tag(int t) {
    for (int k = sp; k >= 1; k--) { if (stk[k]->tag == t) { sp = k - 1; return; } if (stk[k]->tag == T_table && t != T_table) return; }
}
static bool in_pre() { for (int k = sp; k >= 1; k--) if (stk[k]->tag == T_pre || stk[k]->tag == T_textarea) return true; return false; }
static bool head_tag(int t) { return t == T_title || t == T_meta || t == T_link || t == T_style || t == T_script || t == T_base || t == T_noscript || t == T_head || t == T_html || t == T_template; }

// Adds a text node (decoded) to the open element.
static void add_text(const char* raw, unsigned int n, int mode) {
    if (n == 0) return;
    Node* top = stk[sp];
    char* buf = (char*)A(n + 1);
    if (!buf) return;
    unsigned int l = decode_text(raw, n, buf, mode);
    if (l == 0) return;
    if (mode == 0 && l == 1 && buf[0] == ' ' && (!top->last || is_block(top->last->tag) || top->last->tag == T_br)) return;   // blank space between blocks
    Node* t = new_node(1, 0);
    if (!t) return;
    t->text = buf; t->tlen = (unsigned short)(l > 60000 ? 60000 : l); P->text_total += l;
    append(top, t);
}
// A page may only TRY to download a few extra files and only spend a few seconds doing it (downloads block the screen). A hostile page with
// thousands of <img> tags, or pictures from a slow server, used to freeze the whole OS for minutes.
#ifdef SBX_BUILD
// In the ring 3 renderer there is no kernel clock to read directly (the kernel copies it into the mailbox) and no direct network access:
// pictures and style sheets are requested from the kernel with a system call, and the KERNEL decides whether that is allowed.
unsigned int sbx_now();
int sbx_fetch_ex(const char* url, unsigned char** data, unsigned int* len, char* mime, int mimemax, unsigned int maxlen);
#define ticks sbx_now()
#define HTML_FETCH sbx_fetch_ex
#else
extern volatile unsigned int ticks;
#define HTML_FETCH web_fetch_ex
#endif
static bool fetch_budget() {
    if (P->nfetch >= 24 || (ticks - P->t0) > 2000) { limit("too many files to download"); return false; }
    P->nfetch++;
    return true;
}
// Reads a linked style sheet (same site only, text/css only, small) and parses it.
static void load_sheet(const char* href) {
    char abs[WEB_MAX_URL + 8], mime[40]; unsigned char* d; unsigned int l;
    if (!web_resolve(P->url, href, abs, sizeof(abs)) || !web_subresource_ok(P->url, abs)) { P->info.nblocked++; return; }
    if (!fetch_budget()) return;
    int rc = HTML_FETCH(abs, &d, &l, mime, sizeof(mime), 100 * 1024);
    if (rc == 0 && eq(mime, "text/css")) css_parse((const char*)d, (int)l);
    web_free(d);
}
// Reads a start tag at src[i] ('<' followed by a letter): handles attributes, raw-text elements (script, style, title, textarea) and
// the tree. Returns the index after the tag. A tag that never ends is dropped.
static unsigned int start_tag(const char* src, unsigned int n, unsigned int i) {
    char nm[16]; int nl = 0;
    i++;
    while (i < n && (isal(src[i]) || isdg(src[i]) || src[i] == '-' || src[i] == ':')) { if (nl < 15) nm[nl++] = lc(src[i]); i++; }
    nm[nl] = 0;
    int tag = T_unknown;
    for (int k = 1; k < T_unknown; k++) if (eq(nm, tag_names[k])) { tag = k; break; }
    struct { char name[16]; const char* val; unsigned int vl; } at[MAX_ATTRS]; int na = 0; int blocked_attrs = 0;
    bool closed = false;
    while (i < n) {
        while (i < n && (isws(src[i]) || src[i] == '/')) i++;
        if (i >= n) break;
        if (src[i] == '>') { i++; closed = true; break; }
        char an[16]; int al = 0;
        while (i < n && !isws(src[i]) && src[i] != '=' && src[i] != '>' && src[i] != '/') { if (al < 15) an[al++] = lc(src[i]); i++; }
        an[al] = 0;
        while (i < n && isws(src[i])) i++;
        const char* v = ""; unsigned int vl = 0;
        if (i < n && src[i] == '=') {
            i++; while (i < n && isws(src[i])) i++;
            if (i < n && (src[i] == '"' || src[i] == '\'')) {
                char q = src[i++]; unsigned int st = i;
                while (i < n && src[i] != q) i++;
                if (i >= n) break;                                                // the quote never ends: the tag is unterminated
                v = src + st; vl = i - st; i++;
            } else { unsigned int st = i; while (i < n && !isws(src[i]) && src[i] != '>') i++; v = src + st; vl = i - st; }
        }
        if (al == 0) { if (i < n && src[i] != '>') i++; continue; }
        if (an[0] == 'o' && an[1] == 'n') { blocked_attrs++; continue; }                       // onclick= ... never run
        if (na < MAX_ATTRS && want_attr(an)) { scpy(at[na].name, an, 16); at[na].val = v; at[na].vl = vl > MAX_ATTR ? MAX_ATTR : vl; na++; }
    }
    if (!closed) return n;
    P->info.nblocked += blocked_attrs;
    // raw text elements: their content is never parsed as tags
    if (tag == T_script || tag == T_style || tag == T_title || tag == T_textarea) {
        unsigned int st = i, e = i; const char* cn = tag_names[tag]; int cl = slen(cn);
        while (e < n) { if (src[e] == '<' && e + 1 < n && src[e + 1] == '/' && e + 2 + (unsigned)cl <= n && eqn(src + e + 2, cl, cn)) break; e++; }
        unsigned int after = e;
        if (e < n) { while (after < n && src[after] != '>') after++; if (after < n) after++; }
        else after = n;
        if (tag == T_script) { P->info.nscripts++; return after; }
        if (tag == T_style) { css_parse(src + st, (int)(e - st)); return after; }
        if (tag == T_title) {
            if (!P->info.title[0]) { char* t = (char*)A(e - st + 1); if (t) { unsigned int l = decode_text(src + st, e - st, t, 0); while (l && t[0] == ' ') { t++; l--; } while (l && t[l - 1] == ' ') l--; if (l > 63) l = 63; for (unsigned k = 0; k < l; k++) P->info.title[k] = t[k]; P->info.title[l] = 0; } }
            return after;
        }
        // textarea: a node with one text child
        Node* nd = new_node(0, tag); if (!nd) return n;
        append(stk[sp], nd);
        char* buf = (char*)A(e - st + 1);
        if (buf) { unsigned int l = decode_text(src + st, e - st, buf, 1); Node* tx = new_node(1, 0); if (tx) { tx->text = buf; tx->tlen = (unsigned short)(l > 2000 ? 2000 : l); append(nd, tx); } }
        for (int k = 0; k < na; k++) { Attr* a = (Attr*)A(sizeof(Attr)); char* val = a ? (char*)A(at[k].vl + 1) : 0; if (!val) break; unsigned l = decode_text(at[k].val, at[k].vl, val, 2); (void)l; a->name = dup(at[k].name, (unsigned)slen(at[k].name)); a->val = val; a->next = nd->attrs; nd->attrs = a; }
        return after;
    }
    if (tag == T_meta) {                                                       // meta refresh is ignored (a page cannot redirect by itself)
        for (int k = 0; k < na; k++) if (eq(at[k].name, "http-equiv") && at[k].vl >= 7 && eqn(at[k].val, 7, "refresh")) P->info.nblocked++;
        return i;
    }
    if (tag == T_link) {                                                       // only <link rel=stylesheet href=...> matters
        bool css = false; int hk = -1;
        for (int k = 0; k < na; k++) { if (eq(at[k].name, "rel") && at[k].vl >= 10 && eqn(at[k].val, 10, "stylesheet")) css = true; if (eq(at[k].name, "href")) hk = k; }
        if (css && hk >= 0) { char* hv = (char*)A(at[hk].vl + 1); if (hv) { decode_text(at[hk].val, at[hk].vl, hv, 2); load_sheet(hv); } }
        return i;
    }
    if (tag == T_base) return i;
    if (tag == T_unknown && nl == 0) return i;
    // the tree
    if (stk[sp]->tag != T_none && head_tag(tag) == false) for (int k = sp; k >= 1; k--) if (stk[k]->tag == T_head) { sp = k - 1; break; }
    implied_close(tag);
    Node* nd = new_node(0, tag);
    if (!nd) return n;
    if (is_blocked(tag)) P->info.nblocked++;
    for (int k = 0; k < na; k++) {
        Attr* a = (Attr*)A(sizeof(Attr)); char* val = a ? (char*)A(at[k].vl + 1) : 0;
        if (!val) break;
        decode_text(at[k].val, at[k].vl, val, 2);
        a->name = dup(at[k].name, (unsigned)slen(at[k].name)); a->val = val; a->next = nd->attrs; nd->attrs = a;
        if (eq(at[k].name, "href") && at[k].vl >= 11 && eqn(val, 11, "javascript:")) P->info.nblocked++;
    }
    append(stk[sp], nd);
    if (is_void(tag)) return i;
    if (sp >= MAX_DEPTH) { limit("nesting too deep"); return i; }              // too deep: the element stays but cannot hold children
    stk[++sp] = nd;
    return i;
}
// Runs the tokenizer over the whole page.
static void parse_html(const char* src, unsigned int n) {
    unsigned int i = 0;
    while (i < n && !P->stop) {
        if (src[i] == '<' && i + 1 < n) {
            char c = src[i + 1];
            if (c == '!' || c == '?') {
                if (c == '!' && i + 3 < n && src[i + 2] == '-' && src[i + 3] == '-') { unsigned int k = i + 4; while (k + 2 < n && !(src[k] == '-' && src[k + 1] == '-' && src[k + 2] == '>')) k++; i = (k + 2 < n) ? k + 3 : n; }
                else { while (i < n && src[i] != '>') i++; i++; }
                continue;
            }
            if (c == '/' && i + 2 < n && isal(src[i + 2])) {
                unsigned int k = i + 2; char nm[16]; int nl = 0;
                while (k < n && (isal(src[k]) || isdg(src[k]))) { if (nl < 15) nm[nl++] = lc(src[k]); k++; }
                nm[nl] = 0;
                while (k < n && src[k] != '>') k++;
                for (int t = 1; t < T_unknown; t++) if (eq(nm, tag_names[t])) { end_tag(t); break; }
                i = k + 1; continue;
            }
            if (isal(c)) { i = start_tag(src, n, i); continue; }
        }
        unsigned int j = i + 1;
        while (j < n && !(src[j] == '<' && j + 1 < n && (isal(src[j + 1]) || src[j + 1] == '/' || src[j + 1] == '!' || src[j + 1] == '?'))) j++;
        bool pre = in_pre();
        if (pre && src[i] == '\n' && stk[sp]->first == 0) i++;                   // a line break right after <pre> is not shown
        if (j > i) add_text(src + i, j - i, pre ? 1 : 0);
        i = j;
    }
}

// ---------------------------------------------------------------- layout
static int lx, lw, cy, cur_x, line_h, line_first, last_mb, cur_align, cur_link, ldepth;
static bool line_has, sp_pend;
static HItem dummy_item;

// Reserves a new item to paint. When the page has too many items it returns a dummy so callers need no checks.
static HItem* new_item(int type) {
    if (P->nitems >= P->cap) { limit("too many items to draw"); P->stop = true; HItem* d = &dummy_item; for (unsigned k = 0; k < sizeof(HItem); k++) ((char*)d)[k] = 0; d->type = (unsigned char)type; return d; }
    HItem* it = &P->items[P->nitems++];
    for (unsigned k = 0; k < sizeof(HItem); k++) ((char*)it)[k] = 0;
    it->type = (unsigned char)type;
    return it;
}
static int scale_of(const Style* s) { return s->fs >= 22 ? 2 : 1; }                 // the font comes in two sizes: 8x16 and 16x32
static int lh_of(int scale) { return scale * 16 + 2; }

// Finishes the current line: moves its items to their final place (alignment, bottom aligned) and goes down.
static void end_line() {
    if (!line_has) { cur_x = lx; sp_pend = false; line_first = P->nitems; return; }
    int used = cur_x - lx, dx = cur_align == 1 ? (lw - used) / 2 : cur_align == 2 ? lw - used : 0;
    if (dx < 0) dx = 0;
    for (int k = line_first; k < P->nitems; k++) { HItem* it = &P->items[k]; it->x += dx; it->y = cy + line_h - it->h; }
    cy += line_h; cur_x = lx; line_h = 0; line_has = false; sp_pend = false; line_first = P->nitems; last_mb = 0;
}
// Places one word (len characters) on the current line, joined to the previous run when the style is the same.
static void emit_word(const char* s, int len, const Style* st, bool space) {
    int sc = scale_of(st), cw = 8 * sc, w = len * cw, x = cur_x + (space ? cw : 0);
    unsigned char fl = (unsigned char)((st->bold ? F_BOLD : 0) | (st->ul == 1 ? F_UL : 0) | (st->ul == 2 ? F_STRIKE : 0) | (st->ibg != NOCOL ? F_BG : 0));
    HItem* last = P->nitems > line_first ? &P->items[P->nitems - 1] : 0;
    if (last && last->type == I_TEXT && last->scale == sc && last->flags == fl && last->fg == st->fg && last->link == cur_link && (!(fl & F_BG) || last->bg == st->ibg)
        && last->s + last->n + (space ? 1 : 0) == s && last->x + last->w + (space ? cw : 0) == x && last->n + len + 1 < 65000) {
        last->n = (unsigned short)(last->n + len + (space ? 1 : 0)); last->w += w + (space ? cw : 0);
    } else {
        HItem* it = new_item(I_TEXT);
        it->x = x; it->w = w; it->h = 16 * sc; it->s = s; it->n = (unsigned short)len; it->fg = st->fg; it->bg = st->ibg; it->scale = (unsigned char)sc; it->flags = fl; it->link = (unsigned short)cur_link;
    }
    cur_x = x + w; line_has = true;
    if (lh_of(sc) > line_h) line_h = lh_of(sc);
}
// Flows normal text (white space already collapsed) into lines, breaking at spaces.
static void put_text(const char* s, int n, const Style* st) {
    int cw = 8 * scale_of(st), i = 0;
    while (i < n && !P->stop) {
        if (s[i] == ' ') { if (line_has) sp_pend = true; i++; continue; }
        int j = i; while (j < n && s[j] != ' ') j++;
        int ww = (j - i) * cw;
        if (line_has && cur_x - lx + ww + (sp_pend ? cw : 0) > lw) end_line();
        if (cur_x - lx + ww > lw) {                                           // a word wider than a whole line: cut it into pieces
            int k = (lw - (cur_x - lx)) / cw; if (k < 1) k = 1; if (k > j - i) k = j - i;
            emit_word(s + i, k, st, sp_pend); sp_pend = false; end_line(); i += k; continue;
        }
        emit_word(s + i, j - i, st, sp_pend && line_has); sp_pend = false;
        i = j;
    }
}
// Text inside <pre>: every line break is kept, lines are not wrapped (long lines are cut at 400 characters).
static void put_pre(const char* s, int n, const Style* st) {
    int i = 0, sc = scale_of(st);
    while (i < n && !P->stop) {
        int j = i; while (j < n && s[j] != '\n') j++;
        int l = j - i; if (l > 400) l = 400;
        if (l > 0) emit_word(s + i, l, st, false);
        if (j < n) { if (!line_has) { line_h = lh_of(sc); line_has = true; } end_line(); }
        i = j + 1;
    }
}
// Forces a line break (<br>).
static void line_break(const Style* st) { if (!line_has) { line_h = lh_of(scale_of(st)); line_has = true; } end_line(); }

// Collects the text below a node (for button labels, select boxes). At most max-1 characters.
static int node_text(const Node* n, char* out, int max, int o) {
    for (const Node* c = n->first; c && o < max - 1; c = c->next) {
        if (c->kind == 1) { for (int k = 0; k < c->tlen && o < max - 1; k++) if (!(o == 0 && c->text[k] == ' ')) out[o++] = c->text[k]; }
        else if (c->tag != T_option || o == 0) o = node_text(c, out, max, o);
        if (n->tag == T_select && o > 0) break;
    }
    out[o] = 0; return o;
}

// ---- pictures ----
// Reads the size of a baseline/progressive JPEG header. Returns false if it is not one we can decode.
static bool jpeg_size(const unsigned char* d, unsigned int n, int* w, int* h) {
    unsigned int i = 2;
    while (i + 9 < n) {
        if (d[i] != 0xFF) { i++; continue; }
        unsigned char m = d[i + 1];
        if (m == 0xFF) { i++; continue; }
        if (m == 0xC0 || m == 0xC1) { *h = (d[i + 5] << 8) | d[i + 6]; *w = (d[i + 7] << 8) | d[i + 8]; return *w > 0 && *h > 0; }
        if (m == 0xC2) return false;
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) { i += 2; continue; }
        i += 2 + ((d[i + 2] << 8) | d[i + 3]);
    }
    return false;
}
static unsigned int rd32(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24); }
// Decodes an uncompressed 8/24/32-bit BMP into out (w*h pixels). All reads are checked against the file size.
static bool bmp_decode(const unsigned char* d, unsigned int n, unsigned int* out, int w, int h) {
    unsigned int off = rd32(d + 10), dib = rd32(d + 14); int bpp = d[28] | (d[29] << 8);
    unsigned int colors = rd32(d + 46); bool top = (int)rd32(d + 22) < 0;
    if (bpp == 8 && colors == 0) colors = 256;
    unsigned int stride = (((unsigned)w * (unsigned)bpp + 31) / 32) * 4;
    if (off > n || dib < 40 || 14 + dib + (bpp == 8 ? colors * 4 : 0) > n || off + stride * (unsigned)h > n) return false;
    const unsigned char* pal = d + 14 + dib;
    for (int y = 0; y < h; y++) {
        const unsigned char* row = d + off + stride * (unsigned)(top ? y : h - 1 - y);
        for (int x = 0; x < w; x++) {
            unsigned r, g, b;
            if (bpp == 24) { b = row[x * 3]; g = row[x * 3 + 1]; r = row[x * 3 + 2]; }
            else if (bpp == 32) { b = row[x * 4]; g = row[x * 4 + 1]; r = row[x * 4 + 2]; }
            else { unsigned k = row[x]; if (k >= colors) k = 0; b = pal[k * 4]; g = pal[k * 4 + 1]; r = pal[k * 4 + 2]; }
            out[y * w + x] = (r << 16) | (g << 8) | b;
        }
    }
    return true;
}
// Decodes picture bytes (JPEG / BMP / PNG when available) into a new HImg slot. Enforces the size limits. Returns the slot or -1.
static int decode_image(const unsigned char* d, unsigned int n, const char* url) {
    if (P->nimg >= MAX_IMGS) { limit("too many pictures"); return -1; }
    int w = 0, h = 0; int kind = 0;
    if (n > 30 && d[0] == 0xFF && d[1] == 0xD8) { if (!jpeg_size(d, n, &w, &h)) return -1; kind = 1; }
    else if (n > 54 && d[0] == 'B' && d[1] == 'M') { w = (int)rd32(d + 18); h = (int)rd32(d + 22); if (h < 0) h = -h; unsigned int comp = rd32(d + 30); int bpp = d[28] | (d[29] << 8); if (comp != 0 || (bpp != 8 && bpp != 24 && bpp != 32)) return -1; kind = 2; }
#ifdef HAVE_PNG
    else if (n > 33 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G') { w = (d[16] << 24) | (d[17] << 16) | (d[18] << 8) | d[19]; h = (d[20] << 24) | (d[21] << 16) | (d[22] << 8) | d[23]; kind = 3; }
#endif
    if (!kind || w <= 0 || h <= 0 || w > 4096 || h > 4096 || (unsigned)w * (unsigned)h > MAX_IMG_PX || P->img_px + (unsigned)w * (unsigned)h > MAX_IMG_TOT) { limit("picture too big"); return -1; }
    unsigned int* px = (unsigned int*)web_alloc((unsigned)w * (unsigned)h * 4);
    if (!px) return -1;
    bool ok = false; int rw = w, rh = h;
    if (kind == 1) ok = jpeg_decode(d, n, px, w, w, h, &rw, &rh);
    else if (kind == 2) ok = bmp_decode(d, n, px, w, h);
#ifdef HAVE_PNG
    else ok = png_decode(d, n, px, w, w, h, &rw, &rh);
#endif
    if (!ok || rw != w || rh != h) { web_free(px); return -1; }
    HImg* im = &P->img[P->nimg]; im->px = px; im->w = w; im->h = h; im->url = url;
    P->img_px += (unsigned)w * (unsigned)h; P->info.nimages++;
    return P->nimg++;
}
// Finds (or loads) the picture an <img> points to. Only pictures from the page's own site are loaded. Returns the slot or -1.
static int load_image(Node* n) {
    if (n->cnt) return n->cnt - 1;                                             // already tried (cnt = slot + 1, or -1 when it failed)
    const char* src = attr(n, "src"); char abs[WEB_MAX_URL + 8], mime[40]; unsigned char* d = 0; unsigned int l = 0;
    int slot = -1;
    if (!src) { n->cnt = -1; return -2; }
    if (!web_resolve(P->url, src, abs, sizeof(abs)) || !web_subresource_ok(P->url, abs)) { P->info.nblocked++; n->cnt = -1; return -2; }
    for (int k = 0; k < P->nimg; k++) if (P->img[k].url && eq(P->img[k].url, abs)) { n->cnt = k + 1; return k; }
    if (!fetch_budget()) { n->cnt = -1; return -2; }
    int rc = HTML_FETCH(abs, &d, &l, mime, sizeof(mime), 1024 * 1024);
    if (rc == 0 && mime[0] == 'i') { char* u = dup(abs, (unsigned)slen(abs)); slot = decode_image(d, l, u); }
    web_free(d);
    n->cnt = slot >= 0 ? slot + 1 : -1;
    return n->cnt - 1;
}

// ---- links ----
// Registers a link and returns its number (1-based), or 0 when there are too many. The address is resolved now, so the status bar can show it.
static int add_link(const char* href) {
    if (P->nlinks >= MAX_LINKS) return 0;
    char abs[WEB_MAX_URL + 8];
    if (!web_resolve(P->url, href, abs, sizeof(abs))) { P->info.nblocked++; return 0; }
    HLink* l = &P->links[P->nlinks];
    l->url = dup(abs, (unsigned)slen(abs));
    if (!l->url) return 0;
    l->visited = html_visited_cb ? html_visited_cb(abs) : false;
    P->nlinks++;
    return P->nlinks;
}

static void layout_node(Node* n, const Style* ps);
// Lays out all children of a node, one after the other.
static void flow(Node* parent, const Style* st) {
    for (Node* c = parent->first; c && !P->stop; c = c->next) layout_node(c, st);
}
// Draws a coloured strip with a message (used for the form warning and for blocked content). Takes a whole line.
static void banner(const char* msg, unsigned int bg, unsigned int fg, unsigned int border) {
    end_line();
    HItem* b = new_item(I_BOX); b->x = lx; b->y = cy; b->w = lw; b->h = 22; b->bg = bg; b->fg = border; b->flags = F_BG; b->n = 0x1111;
    HItem* t = new_item(I_TEXT); t->x = lx + 6; t->y = cy + 3; t->w = slen(msg) * 8; t->h = 16; t->s = msg; t->n = (unsigned short)slen(msg); t->fg = fg; t->scale = 1;
    cy += 26; last_mb = 0; line_first = P->nitems;
}
// Counts how many characters of text are below a node (to guess how wide a table column wants to be).
static int text_len(const Node* n, int* budget) {
    int t = 0;
    for (const Node* c = n->first; c && (*budget)-- > 0; c = c->next) {
        if (c->kind == 1) t += c->tlen;
        else if (c->tag == T_img) { bool pc; int w = num_of(attr(c, "width"), &pc); t += (w > 0 && !pc ? w / 8 : 8); }
        else if (c->tag == T_input) t += 12;
        else t += text_len(c, budget);
    }
    return t;
}
static const char* label_of(const Node* n, char* buf, int max) {
    const char* v = attr(n, "value");
    if (n->tag == T_button) { if (node_text(n, buf, max, 0) > 0) return buf; }
    if (v && v[0]) { scpy(buf, v, max); return buf; }
    const char* t = attr(n, "type");
    return t && eqn(t, slen(t), "reset") ? "Reset" : "Submit";
}
// Places one form control (read-only) on the current line.
static void put_field(Node* n, const Style* st) {
    const char* type = attr(n, "type"); if (!type) type = "text";
    int kind = FD_TEXT; int w = 0, h = 22; char* txt = 0; int tl = 0;
    char* buf = (char*)A(48); if (!buf) return;
    if (n->tag == T_textarea) { kind = FD_AREA; int cols = num_of(attr(n, "cols"), 0), rows = num_of(attr(n, "rows"), 0); if (cols < 4 || cols > 60) cols = 30; if (rows < 1 || rows > 8) rows = 3; w = cols * 8 + 12; h = rows * 16 + 8; if (n->first && n->first->kind == 1) { txt = (char*)n->first->text; tl = n->first->tlen; } }
    else if (n->tag == T_select) { kind = FD_SELECT; node_text(n, buf, 40, 0); txt = buf; tl = slen(buf); w = (tl + 4) * 8 + 8; if (w < 80) w = 80; }
    else if (n->tag == T_button || eqn(type, slen(type), "submit") || eqn(type, slen(type), "button") || eqn(type, slen(type), "reset")) { kind = FD_BUTTON; txt = (char*)label_of(n, buf, 40); tl = slen(txt); w = tl * 8 + 24; h = 24; }
    else if (eqn(type, slen(type), "checkbox")) { kind = FD_CHECK; w = h = 14; }
    else if (eqn(type, slen(type), "radio")) { kind = FD_RADIO; w = h = 14; }
    else if (eqn(type, slen(type), "hidden")) return;
    else { kind = eqn(type, slen(type), "password") ? FD_PASS : FD_TEXT; int sz = num_of(attr(n, "size"), 0); if (sz < 4 || sz > 50) sz = 20; w = sz * 8 + 12; const char* v = attr(n, "value"); if (!v || !v[0]) { v = attr(n, "placeholder"); } if (v) { scpy(buf, v, 44); txt = buf; tl = slen(buf); } }
    if (w > lw) w = lw;
    if (line_has && cur_x - lx + w + (sp_pend ? 8 : 0) > lw) end_line();
    int x = cur_x + (sp_pend && line_has ? 8 : 0);
    HItem* it = new_item(I_FIELD); it->x = x; it->w = w; it->h = h; it->b = (unsigned char)kind; it->s = txt; it->n = (unsigned short)tl; it->fg = st->fg; it->link = (unsigned short)cur_link;
    if (attr(n, "checked")) it->flags |= F_CHECK;
    if (kind == FD_TEXT && attr(n, "value") == 0) it->flags |= F_UL;                        // F_UL on a text field = the text is a placeholder (grey)
    cur_x = x + w; line_has = true; sp_pend = false;
    if (h + 2 > line_h) line_h = h + 2;
}
// Places an <img> on the current line (or its alt text when it cannot be shown).
static void put_image(Node* n, const Style* st) {
    int slot = load_image(n);
    const char* alt = attr(n, "alt");
    if (slot < 0) {
        const char* s = (alt && alt[0]) ? alt : "picture"; int l = slen(s); if (l > 60) l = 60;
        char* t = (char*)A((unsigned)l + 3); if (!t) return;
        t[0] = '['; for (int k = 0; k < l; k++) t[k + 1] = s[k]; t[l + 1] = ']'; t[l + 2] = 0;
        Style g = *st; g.fg = 0x707070; g.ibg = 0xEEEEEE; g.ul = 0; g.bold = 0;
        put_text(t, l + 2, &g);
        return;
    }
    HImg* im = &P->img[slot]; bool pc; int w = num_of(attr(n, "width"), &pc), h = num_of(attr(n, "height"), 0);
    if (st->w > 0 && !st->wpct) w = st->w;
    if (pc && w > 0) w = lw * w / 100;
    if (w <= 0 && h <= 0) { w = im->w; h = im->h; }
    else if (w <= 0) w = im->w * h / im->h; else if (h <= 0) h = im->h * w / im->w;
    if (w > lw) { h = h * lw / w; w = lw; }
    if (w < 1) w = 1; if (h < 1) h = 1; if (h > 3000) h = 3000;
    if (line_has && cur_x - lx + w > lw) end_line();
    HItem* it = new_item(I_IMG); it->x = cur_x; it->w = w; it->h = h; it->n = (unsigned short)slot; it->link = (unsigned short)cur_link;
    cur_x += w; line_has = true; sp_pend = false;
    if (h + 2 > line_h) line_h = h + 2;
}

static void layout_table(Node* t, const Style* st);
// Lays out a block element: margins, border, padding, background, then its children inside.
static void layout_block(Node* n, Style* st) {
    end_line();
    int ml = st->m[3], mr = st->m[1], pl = st->p[3], pr = st->p[1], bl = st->b[3], br = st->b[1];
    int avail = lw - ml - mr;
    int total;                                                                  // border-box width
    if (st->w >= 0) { int cw = st->wpct ? lw * st->w / 100 : st->w; total = cw + pl + pr + bl + br; if (st->wpct) total = cw; }
    else total = avail;
    if (st->maxw >= 0) { int mx = st->maxpct ? lw * st->maxw / 100 : st->maxw + pl + pr + bl + br; if (total > mx) total = mx; }
    if (total > lw) total = lw;
    if (total < 24) total = 24;
    int x = lx + ml;
    if (st->mal && st->mar) x = lx + (lw - total) / 2; else if (st->mal) x = lx + lw - mr - total;
    int tm = st->m[0], add = tm > last_mb ? tm - last_mb : 0;
    cy += add;
    int top = cy, bi = -1;
    bool painted = st->bg != NOCOL || st->b[0] || st->b[1] || st->b[2] || st->b[3];
    if (painted) { bi = P->nitems; HItem* b = new_item(I_BOX); b->x = x; b->y = top; b->w = total; b->bg = st->bg; b->fg = st->bcset ? st->bc : st->fg; b->flags = st->bg != NOCOL ? F_BG : 0; b->n = (unsigned short)(st->b[0] | (st->b[1] << 4) | (st->b[2] << 8) | (st->b[3] << 12)); }
    cy += st->b[0] + st->p[0];
    bool collapse_top = !(st->b[0] || st->p[0]);
    last_mb = collapse_top ? (tm > last_mb ? tm : last_mb) : 0;
    int s_lx = lx, s_lw = lw, s_al = cur_align;
    lx = x + bl + pl; lw = total - bl - br - pl - pr; if (lw < 8) lw = 8;
    cur_align = st->align; cur_x = lx; line_first = P->nitems;
    if (n->tag == T_li) {                                                       // the bullet or number
        Node* par = n->parent; int num = par ? ++par->cnt : 1;
        if (!st->lsnone) {
            char* m = (char*)A(8); int l = 0;
            if (m) {
                if (par && par->tag == T_ol) { int v = num; char t[8]; int k = 0; if (!v) t[k++] = '0'; while (v && k < 5) { t[k++] = (char)('0' + v % 10); v /= 10; } while (k) m[l++] = t[--k]; m[l++] = '.'; }
                else { m[l++] = (par && par->parent && par->parent->tag == T_li) ? 9 : 7; }
                HItem* it = new_item(I_TEXT); it->s = m; it->n = (unsigned short)l; it->w = l * 8; it->h = 16; it->x = lx - 8 * l - 6; it->y = cy + 1; it->fg = st->fg; it->scale = 1; line_first = P->nitems;
            }
        }
    }
    if (n->tag == T_form) { P->info.nforms++; banner("Read-only form: nothing can be sent from this browser", 0xFFF2C6, 0x5A4200, 0xD9A400); }
    if (n->tag == T_table) layout_table(n, st); else flow(n, st);
    end_line();
    bool pad_b = st->b[2] || st->p[2];
    int bottom;
    if (pad_b) { cy += st->p[2]; bottom = cy + st->b[2]; cy = bottom; last_mb = 0; }
    else bottom = cy - last_mb;                                                 // the last child's bottom margin lies outside this box
    if (bottom < top + st->b[0] + st->p[0]) bottom = top + st->b[0] + st->p[0];
    if (bi >= 0) P->items[bi].h = bottom - top;
    int mb = st->m[2];
    if (pad_b) { cy += mb; last_mb = mb; }
    else if (mb > last_mb) { cy += mb - last_mb; last_mb = mb; }
    lx = s_lx; lw = s_lw; cur_align = s_al; cur_x = lx; line_first = P->nitems;
}
// Lays out a table as a simple grid: column widths come from how much text each column holds, rows are as tall as their tallest cell.
static void layout_table(Node* t, const Style* st) {
    Node* rows[100]; int nrows = 0;
    for (Node* c = t->first; c && nrows < 100; c = c->next) {
        if (c->kind) continue;
        if (c->tag == T_tr) rows[nrows++] = c;
        else if (c->tag == T_thead || c->tag == T_tbody || c->tag == T_tfoot) for (Node* r = c->first; r && nrows < 100; r = r->next) if (!r->kind && r->tag == T_tr) rows[nrows++] = r;
    }
    for (Node* c = t->first; c; c = c->next) if (!c->kind && c->tag == T_caption) layout_node(c, st);          // captions go above
    int saved_border = tbl_border; const char* ba = attr(t, "border"); tbl_border = (ba && num_of(ba, 0) > 0) || st->b[0] ? 1 : 0;
    int pref[10], ncols = 0; for (int k = 0; k < 10; k++) pref[k] = 0;
    for (int r = 0; r < nrows; r++) {
        int col = 0;
        for (Node* c = rows[r]->first; c && col < 10; c = c->next) {
            if (c->kind || (c->tag != T_td && c->tag != T_th)) continue;
            int span = num_of(attr(c, "colspan"), 0); if (span < 1) span = 1; if (span > 4) span = 4; if (col + span > 10) span = 10 - col;
            int bud = 400, pw = text_len(c, &bud) * 8 + 16; if (pw > 700) pw = 700;
            for (int k = 0; k < span; k++) if (pw / span > pref[col + k]) pref[col + k] = pw / span;
            col += span; if (col > ncols) ncols = col;
        }
    }
    if (ncols == 0) { tbl_border = saved_border; return; }
    int tw = st->w >= 0 ? (st->wpct ? lw * st->w / 100 : st->w) : lw; if (tw > lw) tw = lw;
    int sum = 0; for (int k = 0; k < ncols; k++) { if (pref[k] < 24) pref[k] = 24; sum += pref[k]; }
    int wd[10];
    if (sum > tw || st->w >= 0) for (int k = 0; k < ncols; k++) { wd[k] = pref[k] * tw / sum; if (wd[k] < 16) wd[k] = 16; }
    else for (int k = 0; k < ncols; k++) wd[k] = pref[k];
    int total = 0; for (int k = 0; k < ncols; k++) total += wd[k];
    int tx = lx; if (st->mal && st->mar) tx = lx + (lw - total) / 2; else if (total < lw && ((t->parent && t->parent->tag == T_center) || (attr(t, "align") && eqn(attr(t, "align"), 6, "center")))) tx = lx + (lw - total) / 2;
    int s_lx = lx, s_lw = lw;
    for (int r = 0; r < nrows && !P->stop; r++) {
        int y0 = cy, col = 0, rowh = 0, cellbox[10], nc = 0, cellh[10];
        for (Node* c = rows[r]->first; c && col < ncols && !P->stop; c = c->next) {
            if (c->kind || (c->tag != T_td && c->tag != T_th)) continue;
            int span = num_of(attr(c, "colspan"), 0); if (span < 1) span = 1; if (span > 4) span = 4; if (col + span > ncols) span = ncols - col;
            int cw = 0, cx = tx; for (int k = 0; k < col; k++) cx += wd[k]; for (int k = 0; k < span; k++) cw += wd[col + k];
            Style cs; compute_style(c, st, &cs);
            if (cs.disp == D_NONE) { col += span; continue; }
            if (cs.w >= 0 && !cs.wpct && st->w < 0) { /* explicit cell widths are only hints */ }
            int bi = P->nitems; HItem* b = new_item(I_BOX); b->x = cx; b->y = y0; b->w = cw; b->bg = cs.bg; b->fg = cs.bcset ? cs.bc : cs.fg; b->flags = cs.bg != NOCOL ? F_BG : 0; b->n = (unsigned short)(cs.b[0] | (cs.b[1] << 4) | (cs.b[2] << 8) | (cs.b[3] << 12));
            lx = cx + cs.b[3] + cs.p[3]; lw = cw - cs.b[3] - cs.b[1] - cs.p[3] - cs.p[1]; if (lw < 8) lw = 8;
            cy = y0 + cs.b[0] + cs.p[0]; last_mb = 0; cur_x = lx; cur_align = cs.align; line_first = P->nitems;
            flow(c, &cs); end_line();
            int h = cy - y0 + cs.p[2] + cs.b[2]; if (h < 8) h = 8;
            cellbox[nc] = bi; cellh[nc] = h; nc++; if (h > rowh) rowh = h;
            col += span;
        }
        for (int k = 0; k < nc; k++) P->items[cellbox[k]].h = rowh;
        (void)cellh;
        cy = y0 + rowh + (tbl_border ? 0 : 2); last_mb = 0;
    }
    lx = s_lx; lw = s_lw; tbl_border = saved_border;
}

// Lays out one node: text goes into lines, block elements get boxes, special elements (br, hr, img, forms, tables ...) are handled here.
static void layout_node(Node* n, const Style* ps) {
    if (P->stop || ldepth > 70) return;
    if (n->kind == 1) { if (ps->pre) put_pre(n->text, n->tlen, ps); else put_text(n->text, n->tlen, ps); return; }
    if (is_blocked(n->tag)) {
        end_line(); banner("[blocked: embedded content is never loaded]", 0xEEEEEE, 0x606060, 0xB0B0B0); return;
    }
    Style st;
    compute_style(n, ps, &st);
    if (st.disp == D_NONE) return;
    ldepth++;
    int saved_link = cur_link;
    if (n->tag == T_a) {
        const char* href = attr(n, "href");
        if (href) { cur_link = add_link(href); if (cur_link && P->links[cur_link - 1].visited && st.fg == LINK_COL) st.fg = VISIT_COL; }
    }
    if ((n->tag == T_html || n->tag == T_body) && st.bg != NOCOL) P->info.canvas = st.bg;
    switch (n->tag) {
        case T_br: line_break(&st); break;
        case T_hr: {
            end_line(); int mt = 8; cy += mt > last_mb ? mt - last_mb : 0;
            HItem* h = new_item(I_HR); h->x = lx; h->w = lw; if (st.w >= 0) { int w = st.wpct ? lw * st.w / 100 : st.w; if (w < lw) h->w = w; } h->y = cy; h->h = 2; h->fg = st.fg;
            cy += 2 + 8; last_mb = 8; line_first = P->nitems; break;
        }
        case T_img: put_image(n, &st); break;
        case T_input: case T_textarea: case T_select: case T_button: put_field(n, &st); break;
        default:
            if (st.disp == D_INLINE) flow(n, &st);
            else layout_block(n, &st);
    }
    cur_link = saved_link; ldepth--;
}

// Builds the tree and lays the whole page out.
static void build_text_page(const unsigned char* data, unsigned int len) {
    Node* pre = new_node(0, T_pre); Node* body = new_node(0, T_body);
    if (!pre || !body) return;
    append(P->doc, body); append(body, pre);
    char* buf = (char*)A(len + 1);
    if (!buf) return;
    unsigned int o = 0;
    for (unsigned int i = 0; i < len; i++) { unsigned char c = data[i]; if (c == '\n') buf[o++] = '\n'; else if (c == '\t') buf[o++] = ' '; else if (c >= 0x20 && c < 0x7f) buf[o++] = (char)c; else if (c >= 0x80) buf[o++] = '?'; }
    buf[o] = 0;
    // one text node per 2000 characters so no node text is longer than a 16-bit length
    for (unsigned int i = 0; i < o && !P->stop;) { unsigned int e = i + 2000; if (e > o) e = o; else while (e > i && buf[e] != '\n') e--; if (e == i) e = i + 2000 > o ? o : i + 2000; Node* t = new_node(1, 0); if (!t) break; t->text = buf + i; t->tlen = (unsigned short)(e - i + (e < o && buf[e] == '\n' ? 1 : 0)); append(pre, t); i = e + (e < o && buf[e] == '\n' ? 1 : 0); }
}

// ---------------------------------------------------------------- public: load / free
HtmlPage* html_load(const char* url, const unsigned char* data, unsigned int len, const char* mime) {
    HtmlPage* p = (HtmlPage*)web_alloc(sizeof(HtmlPage));
    if (!p) return 0;
    unsigned int cap = 384 * 1024 + len + len / 2; if (cap > 4u * 1024 * 1024) cap = 4u * 1024 * 1024;
    p->ar = (char*)web_alloc(cap);
    if (!p->ar) { web_free(p); return 0; }
    p->ar_cap = cap - 96 * 1024; P = p;                                       // keep 96 KB spare so layout still works when the parse filled the arena
    p->info.canvas = 0xFFFFFF; p->doc = 0; p->nfetch = 0; p->t0 = ticks;
    p->url = dup(url, (unsigned)slen(url));
    p->rules = (Rule*)A(sizeof(Rule) * MAX_RULES); p->decls = (Decl*)A(sizeof(Decl) * MAX_DECLS); p->links = (HLink*)A(sizeof(HLink) * MAX_LINKS);
    p->doc = new_node(0, T_none);
    if (!p->rules || !p->decls || !p->links || !p->doc || !p->url) { web_free(p->ar); web_free(p); return 0; }
    bool image = mime[0] == 'i';
    if (image) {
        Node* body = new_node(0, T_body); Node* img = new_node(0, T_img);
        append(p->doc, body); append(body, img);
        int slot = decode_image(data, len, 0);
        img->cnt = slot >= 0 ? slot + 1 : 0;
        if (slot < 0) { Node* t = new_node(1, 0); t->text = "This picture cannot be shown (unsupported kind, too big or damaged)."; t->tlen = 62; append(body, t); }
        scpy(p->info.title, url, 64);
    } else if (eq(mime, "text/plain") || eq(mime, "text/css")) { build_text_page(data, len); scpy(p->info.title, url, 64); }
    else {
        sp = 0; stk[0] = p->doc;
        parse_html((const char*)data, len);
    }
    if (!p->info.title[0]) scpy(p->info.title, url, 64);
    // items: guess how many we need
    p->cap = 256 + p->nnodes * 3 + (int)(p->text_total / 4); if (p->cap > MAX_ITEMS) p->cap = MAX_ITEMS;
    p->items = (HItem*)web_alloc(sizeof(HItem) * (unsigned)p->cap);
    if (!p->items) { html_free(p); return 0; }
    p->stop = false; p->ar_cap = cap;
    lx = 0; lw = HTML_W; cy = 0; cur_x = 0; line_h = 0; line_first = 0; last_mb = 0; cur_align = 0; cur_link = 0; ldepth = 0; line_has = false; sp_pend = false; tbl_border = 0;
    Style root; compute_style(p->doc, 0, &root);
    layout_node(p->doc, &root);
    end_line();
    p->info.height = cy + 8;
    p->info.nnodes = p->nnodes;
    if (p->img_px == 0) { /* nothing */ }
    return p;
}
// Frees everything a page holds.
void html_free(HtmlPage* p) {
    if (!p) return;
    for (int i = 0; i < p->nimg; i++) web_free(p->img[i].px);
    web_free(p->items); web_free(p->ar); web_free(p);
}
const HtmlInfo* html_info(const HtmlPage* p) { return &p->info; }
const char* html_link_url(const HtmlPage* p, int link) { return (link >= 0 && link < p->nlinks) ? p->links[link].url : 0; }
// Which link is at page position (px,py)? Returns its index or -1.
int html_link_at(const HtmlPage* p, int px, int py) {
    for (int k = p->nitems - 1; k >= 0; k--) {
        const HItem* it = &p->items[k];
        if (it->link && px >= it->x && px < it->x + it->w && py >= it->y && py < it->y + it->h && (it->type == I_TEXT || it->type == I_IMG || it->type == I_FIELD)) return it->link - 1;
    }
    return -1;
}

// ---------------------------------------------------------------- find in page
// Does the item text have the needle at offset o?
static bool match_at(const HItem* it, int o, const char* nd, int nl) {
    if (o + nl > it->n) return false;
    for (int k = 0; k < nl; k++) if (lc(it->s[o + k]) != lc(nd[k])) return false;
    return true;
}
// Sets the search text and counts the matches (0 clears the search).
int html_find_set(HtmlPage* p, const char* needle) {
    scpy(p->find, needle, 40); p->find_total = 0; p->find_item = -1; p->find_off = 0;
    int nl = slen(p->find);
    if (!nl) return 0;
    for (int k = 0; k < p->nitems; k++) { const HItem* it = &p->items[k]; if (it->type != I_TEXT) continue; for (int o = 0; o + nl <= it->n; o++) if (match_at(it, o, p->find, nl)) { p->find_total++; o += nl - 1; } }
    return p->find_total;
}
// Makes match number k (0-based) the current one and returns its y position in the page (or -1).
int html_find_go(HtmlPage* p, int k) {
    int nl = slen(p->find), c = 0; if (!nl) return -1;
    for (int i = 0; i < p->nitems; i++) { const HItem* it = &p->items[i]; if (it->type != I_TEXT) continue; for (int o = 0; o + nl <= it->n; o++) if (match_at(it, o, p->find, nl)) { if (c == k) { p->find_item = i; p->find_off = o; return it->y; } c++; o += nl - 1; } }
    return -1;
}

// ---------------------------------------------------------------- painting
// Draws one run of text. Only characters inside the visible rectangle are drawn.
static void draw_run(const HItem* it, int x, int y, int cx0, int cx1, const HtmlPage* p, int idx) {
    int cw = 8 * it->scale;
    if (it->flags & F_BG) gfx_fill(x, y, it->w, it->h, it->bg);
    int nl = slen(p->find);
    if (nl) for (int o = 0; o + nl <= it->n; o++) if (match_at(it, o, p->find, nl)) { bool cur = (idx == p->find_item && o == p->find_off); gfx_fill(x + o * cw, y, nl * cw, it->h, cur ? 0xFF9632 : 0xFFE95A); o += nl - 1; }
    int first = (cx0 - x) / cw; if (first < 0) first = 0;
    for (int k = first; k < it->n; k++) {
        int px = x + k * cw; if (px >= cx1) break;
        unsigned char ch = (unsigned char)it->s[k];
        if (ch == ' ') continue;
        if (it->scale == 1) { gfx_char(px, y, ch, it->fg, -1); if (it->flags & F_BOLD) gfx_char(px + 1, y, ch, it->fg, -1); }
        else { gfx_char_scaled(px, y, ch, it->fg, it->scale); if (it->flags & F_BOLD) gfx_char_scaled(px + 1, y, ch, it->fg, it->scale); }
    }
    if (it->flags & F_UL) gfx_hline(x, y + it->h - 1, it->w, it->fg);
    if (it->flags & F_STRIKE) gfx_hline(x, y + it->h / 2, it->w, it->fg);
}
// Draws a form control (it only looks like one: nothing can be typed into it).
static void draw_field(const HItem* it, int x, int y) {
    int w = it->w, h = it->h;
    if (it->b == FD_BUTTON) {
        gfx_gradient_v(x, y, w, h, 0xFDFEFF, 0xD8E2EF); gfx_rect(x, y, w, h, 0x7A8FAA);
        for (int k = 0; k < it->n; k++) gfx_char(x + (w - it->n * 8) / 2 + k * 8, y + (h - 16) / 2, (unsigned char)it->s[k], 0x14202E, -1);
    } else if (it->b == FD_CHECK || it->b == FD_RADIO) {
        gfx_fill(x, y, w, h, 0xFFFFFF); gfx_rect(x, y, w, h, 0x7A8FAA);
        if (it->flags & F_CHECK) { if (it->b == FD_CHECK) { for (int k = 0; k < 4; k++) { gfx_pixel(x + 3 + k, y + 6 + k, 0x103060); gfx_pixel(x + 3 + k, y + 7 + k, 0x103060); } for (int k = 0; k < 6; k++) { gfx_pixel(x + 6 + k, y + 9 - k, 0x103060); gfx_pixel(x + 6 + k, y + 10 - k, 0x103060); } } else gfx_fill(x + 4, y + 4, 6, 6, 0x103060); }
    } else {
        gfx_fill(x, y, w, h, 0xFFFFFF); gfx_rect(x, y, w, h, 0x7A8FAA); gfx_hline(x + 1, y + 1, w - 2, 0xC8D2E0);
        unsigned int col = (it->flags & F_UL) ? 0x909090 : 0x202020;
        for (int k = 0; k < it->n && 4 + k * 8 + 8 < w; k++) gfx_char(x + 6 + k * 8, y + (it->b == FD_AREA ? 4 : 3), it->b == FD_PASS ? '*' : (unsigned char)it->s[k], col, -1);
        if (it->b == FD_SELECT) { gfx_fill(x + w - 18, y + 1, 17, h - 2, 0xE4EAF3); gfx_char(x + w - 14, y + 3, 0x1F, 0x203040, -1); }
    }
}
// Paints the visible part of the page into screen rectangle (x, y, w, h); scroll = how many page pixels are above the top edge.
void html_draw(const HtmlPage* p, int x, int y, int w, int h, int scroll) {
    gfx_fill(x, y, w, h, p->info.canvas);
    gfx_clip(x, y, w, h);
    for (int k = 0; k < p->nitems; k++) {
        const HItem* it = &p->items[k];
        int sy = y + it->y - scroll;
        if (sy + it->h <= y || sy >= y + h) continue;
        int sx = x + it->x;
        switch (it->type) {
            case I_TEXT: draw_run(it, sx, sy, x, x + w, p, k); break;
            case I_BOX: {
                if (it->flags & F_BG) gfx_fill(sx, sy, it->w, it->h, it->bg);
                int bt = it->n & 15, br = (it->n >> 4) & 15, bb = (it->n >> 8) & 15, bl = (it->n >> 12) & 15;
                if (bt) gfx_fill(sx, sy, it->w, bt, it->fg); if (bb) gfx_fill(sx, sy + it->h - bb, it->w, bb, it->fg);
                if (bl) gfx_fill(sx, sy, bl, it->h, it->fg); if (br) gfx_fill(sx + it->w - br, sy, br, it->h, it->fg);
                break;
            }
            case I_HR: gfx_hline(sx, sy, it->w, 0x9AA5B5); gfx_hline(sx, sy + 1, it->w, 0xFFFFFF); break;
            case I_IMG: { const HImg* im = &p->img[it->n]; gfx_blit_scaled(sx, sy, it->w, it->h, im->px, im->w, im->h, im->w); if (it->link) gfx_rect(sx, sy, it->w, it->h, LINK_COL); break; }
            case I_FIELD: draw_field(it, sx, sy); break;
        }
    }
    gfx_noclip();
}

#ifdef HTML_HOST_TEST
#include <stdio.h>
// Host-only debugging helper (not part of the kernel build): prints every item of a laid-out page.
void html_dump(HtmlPage* p) {
    for (int k = 0; k < p->nitems; k++) {
        HItem* it = &p->items[k];
        printf("%4d t%d x%-4d y%-5d w%-4d h%-4d l%-3d ", k, it->type, it->x, it->y, it->w, it->h, it->link);
        if (it->type == I_TEXT) printf("\"%.*s\"", it->n, it->s);
        printf("\n");
    }
}
#endif
