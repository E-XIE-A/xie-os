// XIE Assistant brain, part 2: tokeniser, typo-tolerant matching, synonyms, slot extraction and the unit table.
#include "gfx_assist_int.h"

Tok T[MAXTOK]; int NT; char RAW[200]; Slots S;

static bool isal(char c) { return (c >= 'a' && c <= 'z') || c == '_'; }
static bool isdg(char c) { return c >= '0' && c <= '9'; }

// ---- edit distance (Damerau-Levenshtein: a swapped pair of letters counts as ONE typo) ----
int edit_dist(const char* a, const char* b, int limit) {
    int la = as_len(a), lb = as_len(b);
    if (la > 23 || lb > 23) return limit + 1;
    if ((la > lb ? la - lb : lb - la) > limit) return limit + 1;
    int d[3][24];                                         // only three rows are needed
    for (int j = 0; j <= lb; j++) d[0][j] = j;
    for (int i = 1; i <= la; i++) {
        int* cur = d[i % 3]; int* prev = d[(i + 2) % 3]; int* pp = d[(i + 1) % 3];
        cur[0] = i;
        for (int j = 1; j <= lb; j++) {
            int c = a[i - 1] == b[j - 1] ? 0 : 1;
            int v = prev[j - 1] + c; if (prev[j] + 1 < v) v = prev[j] + 1; if (cur[j - 1] + 1 < v) v = cur[j - 1] + 1;
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1] && pp[j - 2] + 1 < v) v = pp[j - 2] + 1;
            cur[j] = v;
        }
    }
    return d[la % 3][lb];
}
// how many typos we forgive in a keyword of this length: short words must be exact
static int allowed(int len) { return len >= 8 ? 2 : (len >= 4 ? 1 : 0); }
bool word_like(const char* tok, const char* kw) {
    if (as_eq(tok, kw)) return true;
    int l = as_len(kw), a = allowed(l), tl = as_len(tok);
    if (!a || tl < 3) return false;
    if (tl == 3 && !(l == 4 && kw[0] == tok[0] && kw[3] == tok[2] && edit_dist(tok, kw, 1) <= 1)) return false;   // "opn" -> "open"
    if (tl == l - 1 && l == 4 && tl == 3) return true;
    if (l <= 4 && tl != l) return false;                  // very short keywords: only swapped/wrong letters count, not extra ones
    if ((tl == l + 1 && tok[tl - 1] == 's' && tok[l - 1] == kw[l - 1]) || (l == tl + 1 && kw[l - 1] == 's' && tok[tl - 1] == kw[tl - 1])) {   // singular/plural pairs are different words, not typos
        int k = 0; while (k < (tl < l ? tl : l) && tok[k] == kw[k]) k++;
        if (k >= (tl < l ? tl : l)) return false;
    }
    if (l <= 5 && tok[0] != kw[0]) return false;          // short words: the first letter must be right
    return edit_dist(tok, kw, a) <= a;
}
bool tok_is(int i, const char* kw) { return T[i].kind == TK_WORD && word_like(T[i].w, kw); }
bool has_word(const char* kw) { for (int i = 0; i < NT; i++) if (tok_is(i, kw)) return true; return false; }
bool has_exact(const char* kw) { for (int i = 0; i < NT; i++) if (T[i].kind == TK_WORD && as_eq(T[i].w, kw)) return true; return false; }

// ---- synonyms: a word is replaced by one or more canonical words ----
struct Syn { const char* a; const char* b; };
static const Syn syn[] = {
    { "launch", "open" }, { "fire", "open" }, { "boot", "open" }, { "quit", "close" }, { "exit", "close" }, { "terminate", "close" }, { "kill", "close" },
    { "hide", "minimize" }, { "minimise", "minimize" }, { "shrink", "minimize" }, { "iconify", "minimize" },
    { "louder", "volume up" }, { "quieter", "volume down" }, { "softer", "volume down" }, { "unmute", "volume unmute" }, { "mute", "volume mute" },
    { "whats", "what" }, { "hows", "how" }, { "wheres", "where" }, { "thx", "thanks" }, { "thank", "thanks" }, { "ty", "thanks" }, { "cheers", "thanks" },
    { "hello", "hi" }, { "hey", "hi" }, { "hiya", "hi" }, { "howdy", "hi" }, { "yo", "hi" }, { "greetings", "hi" },
    { "goodbye", "bye" }, { "cya", "bye" }, { "farewell", "bye" }, { "ram", "memory" }, { "heap", "memory" }, { "hdd", "disk" }, { "storage", "disk" },
    { "pls", "please" }, { "plz", "please" }, { "gonna", "going" }, { "wanna", "want" }, { "ls", "list" }, { "dir", "list" },
    { "quieten", "volume down" }, { "lower", "down" }, { "raise", "up" }, { "increase", "up" }, { "decrease", "down" }, { "reduce", "down" },
};
static const char* const numw[] = { "zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine", "ten", "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen", "seventeen", "eighteen", "nineteen" };
static const char* const tens[] = { "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety" };

static void add_tok(const char* w, int n, int s, int e, int kind) {
    if (NT >= MAXTOK || n <= 0 || n > 22) return;
    Tok& t = T[NT++]; for (int i = 0; i < n; i++) t.w[i] = w[i]; t.w[n] = 0; t.s = (short)s; t.e = (short)e; t.kind = (unsigned char)kind; t.used = 0; t.val = 0;
    if (kind == TK_NUM || kind == TK_TIME) {
        double v = 0, f = 0, sc = 0.1; bool dot = false; int colon = -1;
        for (int i = 0; i < n; i++) {
            if (w[i] == ':') { colon = i; break; }
            if (w[i] == '.') { dot = true; continue; }
            if (dot) { f += (w[i] - '0') * sc; sc *= 0.1; } else v = v * 10 + (w[i] - '0');
        }
        t.val = v + f;
        if (colon >= 0) { double m = 0; for (int i = colon + 1; i < n && isdg(w[i]); i++) m = m * 10 + (w[i] - '0'); t.val = v * 60 + m; }
    }
}

void tokenize(const char* raw) {
    as_cpy(RAW, raw, 200); NT = 0;
    int n = as_len(RAW);
    for (int i = 0; i < n;) {
        char c = as_lc(RAW[i]);
        if (!(isal(c) || isdg(c))) { i++; continue; }
        int st = i; char run[40]; int rl = 0; bool ext = false;
        while (i < n && rl < 38) {                                   // one run of letters, digits, '.', ':' and apostrophes
            char d = as_lc(RAW[i]);
            if (d == '\'') { i++; continue; }
            if (isal(d) || isdg(d)) { run[rl++] = d; i++; continue; }
            if ((d == '.' || d == ':') && i + 1 < n && (isal(as_lc(RAW[i + 1])) || isdg(as_lc(RAW[i + 1]))) && rl > 0) { if (d == '.' && isal(as_lc(RAW[i + 1])) && isal(run[rl - 1])) ext = true; if (d == '.' && isal(as_lc(RAW[i + 1])) && isdg(run[rl - 1])) ext = true; run[rl++] = d; i++; continue; }
            break;
        }
        run[rl] = 0;
        if (ext) { add_tok(run, rl, st, i, TK_FILE); continue; }
        int j = 0;                                                   // split letters from digits
        while (j < rl) {
            int k = j;
            if (isdg(run[j])) { bool colon = false; while (k < rl && (isdg(run[k]) || run[k] == '.' || run[k] == ':')) { if (run[k] == ':') colon = true; k++; } add_tok(run + j, k - j, st, i, colon ? TK_TIME : TK_NUM); }
            else { while (k < rl && isal(run[k])) k++; add_tok(run + j, k - j, st, i, TK_WORD); }
            if (k == j) k++;
            j = k;
        }
    }
    // number words: "five", "twenty five"
    for (int i = 0; i < NT; i++) {
        if (T[i].kind != TK_WORD) continue;
        int v = -1; for (int k = 0; k < 20; k++) if (as_eq(T[i].w, numw[k])) v = k;
        for (int k = 0; k < 8; k++) if (as_eq(T[i].w, tens[k])) v = 20 + k * 10;
        if (v < 0) continue;
        T[i].kind = TK_NUM; T[i].val = v; T[i].w[0] = '0'; T[i].w[1] = 0;
        if (v >= 20 && i + 1 < NT && T[i + 1].kind == TK_WORD) { for (int k = 1; k < 10; k++) if (as_eq(T[i + 1].w, numw[k])) { T[i].val += k; T[i].e = T[i + 1].e; for (int m = i + 1; m < NT - 1; m++) T[m] = T[m + 1]; NT--; break; } }
    }
    // synonyms (a word may expand into two words)
    for (int i = 0; i < NT; i++) {
        if (T[i].kind != TK_WORD) continue;
        for (unsigned k = 0; k < sizeof(syn) / sizeof(syn[0]); k++) if (as_eq(T[i].w, syn[k].a)) {
            const char* b = syn[k].b; int l1 = 0; while (b[l1] && b[l1] != ' ') l1++;
            int s = T[i].s, e = T[i].e;
            if (b[l1] == ' ' && NT < MAXTOK) { for (int m = NT; m > i + 1; m--) T[m] = T[m - 1]; NT++; T[i + 1] = T[i]; as_cpy(T[i + 1].w, b + l1 + 1, 24); T[i + 1].s = (short)s; T[i + 1].e = (short)e; }
            for (int m = 0; m < l1; m++) T[i].w[m] = b[m];
            T[i].w[l1] = 0;
            if (b[l1] == ' ') i++;                         // do not expand the word we just inserted
            break;
        }
    }
}

// ---- words that carry no meaning of their own ----
static const char* const stops = " the a an please me my you your can could would will do does did i to for of in on at is are am it its this that and or with some any all just now then so also kindly want need like going give tell what how up down new again ";
bool is_stop(const char* w) { char b[28]; int n = as_len(w); if (n > 20) return false; b[0] = ' '; for (int i = 0; i < n; i++) b[i + 1] = w[i]; b[n + 1] = ' '; b[n + 2] = 0;
    for (const char* s = stops; *s; s++) { int k = 0; while (b[k] && s[k] == b[k]) k++; if (!b[k]) return true; } return false; }

// ---- app names ----
static const char* const appn[GA_COUNT] = { "Calculator", "System Info", "Paint", "Minesweeper", "Notes", "Files", "Terminal", "Snake", "Settings", "Media Player", "Files", "Notepad", "Pictures", "Clock", "Task Manager", "Settings", "Help", "Code", "Photo Lab", "Video Editor", "Web Browser", "Assistant", "Beats", "Unit Converter", "Calendar", "To-Do", "PDF Reader" };
const char* app_name(int a) { return (a >= 0 && a < GA_COUNT) ? appn[a] : "that app"; }
struct AppAlias { signed char app; const char* names; };      // names separated by '|', words by ' '
static const AppAlias aliases[] = {
    { GA_CALC, "calculator|calc" }, { GA_NOTEPAD, "notepad|text editor|note pad|editor|wordpad" }, { GA_EXPLORER, "files|file manager|explorer|file explorer|folders|file browser" },
    { GA_PICTURES, "pictures|photos|gallery|image viewer|picture viewer|pics" }, { GA_MEDIA, "media player|music player|media|video player|player" },
    { GA_PAINT, "paint|drawing|mspaint" }, { GA_CLOCK, "clock|calendar" }, { GA_TERMINAL, "terminal|console|shell|command line|command prompt|cmd" },
    { GA_CONTROL, "settings|control panel|preferences|options|setting" }, { GA_TASKMGR, "task manager|taskmgr|processes|task mgr" }, { GA_HELP, "help|manual|documentation" },
    { GA_CODE, "code editor|code|ide|vscode" }, { GA_IMAGE, "photo lab|photolab|photo editor|image editor" }, { GA_VIDEO, "video editor|movie editor|movie maker" }, { GA_BEATS, "beats|beat maker|drum machine|music studio" },
    { GA_BROWSER, "web browser|browser|web|internet browser|www" }, { GA_SNAKE, "snake" }, { GA_UNITS, "unit converter|units converter" }, { GA_CAL, "calendar" }, { GA_TODO, "to-do|todo|to do list|todo list" }, { GA_PDF, "pdf reader|pdf viewer|pdf" }, { GA_MINES, "minesweeper|mine sweeper" },
    { GA_SYSINFO, "system info|system information|system properties|sysinfo|my computer" },
};
// does the alias phrase start at token i? returns how many tokens it covers (0 = no)
static int phrase_at(int i, const char* ph) {
    int k = 0; const char* p = ph;
    for (;;) {
        char w[24]; int n = 0; while (*p && *p != ' ' && n < 22) w[n++] = *p++; w[n] = 0;
        if (i + k >= NT || T[i + k].kind != TK_WORD || !word_like(T[i + k].w, w)) return 0;
        k++;
        if (*p == ' ') p++; else break;
    }
    return k;
}
static int find_app(int i, int* len) {                        // longest alias at token i
    int best = 0, app = -1;
    for (unsigned a = 0; a < sizeof(aliases) / sizeof(aliases[0]); a++) {
        const char* p = aliases[a].names;
        for (;;) {
            char ph[40]; int n = 0; while (*p && *p != '|' && n < 38) ph[n++] = *p++; ph[n] = 0;
            int l = phrase_at(i, ph); if (l > best) { best = l; app = aliases[a].app; }
            if (*p == '|') p++; else break;
        }
    }
    *len = best; return app;
}

// ---- units ----
struct UnitDef { char kind; double f; const char* names; };    // names: first = display; '~' = only right after a number or a joiner word
static const UnitDef units[] = {
    { 0, 0.001, "mm millimeter millimetre millimeters millimetres" }, { 0, 0.01, "cm centimeter centimetre centimeters centimetres" },
    { 0, 1, "m meter metre meters metres" }, { 0, 1000, "km kilometer kilometre kilometers kilometres kms" },
    { 0, 0.0254, "~in inch inches" }, { 0, 0.3048, "ft foot feet" }, { 0, 0.9144, "yd yard yards" }, { 0, 1609.344, "mi mile miles" },
    { 1, 1e-6, "mg milligram milligrams" }, { 1, 0.001, "g gram grams" }, { 1, 1, "kg kilogram kilograms kilo kilos" }, { 1, 1000, "tonne tonnes ton tons" },
    { 1, 0.45359237, "lb pound pounds lbs" }, { 1, 0.028349523125, "oz ounce ounces" },
    { 2, 0.001, "ms millisecond milliseconds" }, { 2, 1, "s second seconds sec secs" }, { 2, 60, "min minute minutes mins" }, { 2, 3600, "h hour hours hr hrs" },
    { 2, 86400, "day days" }, { 2, 604800, "week weeks" }, { 2, 2629800, "month months" }, { 2, 31557600, "year years" },
    { 3, 0.125, "bit bits" }, { 3, 1, "byte bytes" }, { 3, 1024, "KB kb kilobyte kilobytes kib" }, { 3, 1048576, "MB mb megabyte megabytes mib" },
    { 3, 1073741824.0, "GB gb gigabyte gigabytes gib" }, { 3, 1099511627776.0, "TB tb terabyte terabytes tib" },
    { 4, 0, "C c celsius centigrade" }, { 4, 0, "F f fahrenheit" }, { 4, 0, "K k kelvin" },
    { 5, 1, "mps" }, { 5, 0.277777777778, "kph kmh" }, { 5, 0.44704, "mph" }, { 5, 0.514444444444, "knot knots kn" },
    { 6, 0.001, "ml millilitre milliliter millilitres milliliters" }, { 6, 1, "l litre liter litres liters" }, { 6, 3.785411784, "gal gallon gallons" },
};
#define NUNITS ((int)(sizeof(units) / sizeof(units[0])))
int unit_kind(int u) { return units[u].kind; }
static char unit_disp[16];
const char* unit_name(int u) { const char* p = units[u].names; if (*p == '~') p++; int n = 0; while (*p && *p != ' ' && n < 14) unit_disp[n++] = *p++; unit_disp[n] = 0; return unit_disp; }
int unit_find(int ti, bool amb) {
    if (T[ti].kind != TK_WORD) return -1;
    const char* w = T[ti].w; int wl = as_len(w);
    for (int u = 0; u < NUNITS; u++) {
        const char* p = units[u].names;
        for (;;) {
            char nm[24]; bool tilde = false; int n = 0;
            if (*p == '~') { tilde = true; p++; }
            while (*p && *p != ' ' && n < 22) nm[n++] = *p++;
            nm[n] = 0;
            for (int k = 0; k < n; k++) nm[k] = as_lc(nm[k]);
            bool risky = tilde || n == 1;                      // "in", "m", "c" ... only count right after a number or a joiner
            if (!risky || amb) {
                if (as_eq(w, nm)) return u;
                if (n >= 7 && wl >= 6 && edit_dist(w, nm, 2) <= 2) return u;   // kilometres / kilometers ...
            }
            if (*p == ' ') p++; else break;
        }
    }
    return -1;
}
bool unit_convert(double v, int from, int to, double* out) {
    if (units[from].kind != units[to].kind) return false;
    if (units[from].kind == 4) {                              // temperature: via Celsius (0 = C, 1 = F, 2 = K)
        int a = from - 28, b = to - 28; double c = a == 0 ? v : (a == 1 ? (v - 32) * 5 / 9 : v - 273.15);
        *out = b == 0 ? c : (b == 1 ? c * 9 / 5 + 32 : c + 273.15); return true;
    }
    *out = v * units[from].f / units[to].f; return true;
}

// ---- slot extraction ----
static const char* const folders[] = { "documents|docs|document", "music|songs", "pictures|photos|images|pics", "videos|movies|video", "system", "drive|root|everything|disk" };
static const char* const walls[] = { "aurora", "blue|ocean|sky", "green|forest|lime", "purple|violet|lavender|pink", "sunset|orange|red|warm", "graphite|grey|gray|black|dark" };
static bool any_of(int i, const char* list) {
    const char* p = list;
    for (;;) { char w[20]; int n = 0; while (*p && *p != '|' && n < 18) w[n++] = *p++; w[n] = 0; if (tok_is(i, w)) return true; if (*p == '|') p++; else break; }
    return false;
}
// duration words: returns seconds per unit or 0
static long dur_unit(int i) {
    if (T[i].kind != TK_WORD) return 0;
    const char* w = T[i].w;
    if (as_eq(w, "s") || as_eq(w, "sec") || as_eq(w, "secs") || word_like(w, "second") || word_like(w, "seconds")) return 1;
    if (as_eq(w, "m") || as_eq(w, "min") || as_eq(w, "mins") || word_like(w, "minute") || word_like(w, "minutes")) return 60;
    if (as_eq(w, "h") || as_eq(w, "hr") || as_eq(w, "hrs") || word_like(w, "hour") || word_like(w, "hours")) return 3600;
    if (as_eq(w, "day") || as_eq(w, "days")) return 86400;
    return 0;
}
void find_slots() {
    S.napps = 0; S.has_num = false; S.has_dur = false; S.has_clock = false; S.pct = false; S.folder = 0; S.wall = -1; S.file_tok = -1; S.dur = 0;
    for (int i = 0; RAW[i]; i++) if (RAW[i] == '%') S.pct = true;
    for (int i = 0; i < NT; i++) if (T[i].kind == TK_WORD && (as_eq(T[i].w, "percent") || as_eq(T[i].w, "pct"))) S.pct = true;
    // apps
    for (int i = 0; i < NT && S.napps < 4; i++) {
        if (T[i].kind != TK_WORD) continue;
        int l; int a = find_app(i, &l);
        if (a >= 0) { for (int k = 0; k < l; k++) T[i + k].used = 1; bool dup = false; for (int k = 0; k < S.napps; k++) if (S.apps[k] == a) dup = true; if (!dup) S.apps[S.napps++] = a; i += l - 1; }
    }
    // durations: [number | a | an | half] unit, summed ("1 hour 30 minutes", "half an hour")
    for (int i = 0; i < NT; i++) {
        double q = -1; int u = i + 1;
        if (T[i].kind == TK_NUM) q = T[i].val;
        else if (T[i].kind == TK_WORD && (as_eq(T[i].w, "a") || as_eq(T[i].w, "an"))) q = 1;
        else if (T[i].kind == TK_WORD && as_eq(T[i].w, "half")) { q = 0.5; if (u < NT && T[u].kind == TK_WORD && (as_eq(T[u].w, "an") || as_eq(T[u].w, "a"))) u++; }
        if (q < 0 || u >= NT) continue;
        long du = dur_unit(u); if (!du) continue;
        if (du == 60 && as_eq(T[u].w, "m") && T[i].kind != TK_NUM) continue;
        S.has_dur = true; S.dur += (long)(q * du + 0.5); T[i].used = T[u].used = 1; if (u > i + 1) T[i + 1].used = 1; i = u;
    }
    // clock time: "7:30", "7 pm", "7pm", "noon", "midnight"
    for (int i = 0; i < NT && !S.has_clock; i++) {
        int h = -1, m = 0; int last = i;
        if (T[i].kind == TK_TIME) { h = (int)(T[i].val / 60); m = (int)T[i].val % 60; }
        else if (T[i].kind == TK_NUM && i + 1 < NT && T[i + 1].kind == TK_WORD && (as_eq(T[i + 1].w, "am") || as_eq(T[i + 1].w, "pm")) && !T[i].used) { h = (int)T[i].val; }
        else if (T[i].kind == TK_WORD && as_eq(T[i].w, "noon")) { h = 12; m = 0; }
        else if (T[i].kind == TK_WORD && as_eq(T[i].w, "midnight")) { h = 0; m = 0; }
        if (h < 0 || h > 24) continue;
        if (i + 1 < NT && T[i + 1].kind == TK_WORD && (as_eq(T[i + 1].w, "am") || as_eq(T[i + 1].w, "pm"))) {
            bool pm = T[i + 1].w[0] == 'p'; if (h == 12) h = 0; if (pm) h += 12; last = i + 1;
        } else if (T[i].kind == TK_NUM) { bool at = i > 0 && T[i - 1].kind == TK_WORD && as_eq(T[i - 1].w, "at"); if (!at || T[i].used) continue; h = h % 24; S.cm = 0; S.ch = h; S.has_clock = true; T[i].used = 1; S.cm = -1; continue; }
        S.ch = h % 24; S.cm = m; S.has_clock = true;
        for (int k = i; k <= last; k++) T[k].used = 1;
    }
    for (int i = 0; i < NT; i++) {
        if (T[i].kind == TK_NUM && !T[i].used && !S.has_num) { S.has_num = true; S.num = T[i].val; }
        if (T[i].kind == TK_FILE && S.file_tok < 0) S.file_tok = i;
        if (T[i].kind == TK_WORD) {
            for (int f = 0; f < 6; f++) if (!S.folder && any_of(i, folders[f])) S.folder = f + 1;
            for (int w = 0; w < 6; w++) if (S.wall < 0 && any_of(i, walls[w])) S.wall = w;
        }
    }
}
