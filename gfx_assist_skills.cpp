// XIE Assistant brain, part 3: the skills. Each skill is a small function that reads the tokens/slots of the sentence,
// does something through the OS table (OS->...) and writes its answer with put().
#include "gfx_assist_int.h"

Out O; const AssistOS* OS; char g_name[16] = "ARC"; Ctx C;
static unsigned g_rot;
unsigned rot() { return g_rot++; }
void put(const char* s) { while (*s && O.n < O.max - 1) O.p[O.n++] = *s++; O.p[O.n] = 0; }
void putn(double v) { char b[40]; assist_format_number(v, b, 40); put(b); }
static void puti(long v) { putn((double)v); }
void pick(int n, const char* const* o) { put(o[rot() % n]); }
static void nl() { put("\n"); }

static unsigned now_ticks() { return OS && OS->ticks ? OS->ticks() : 0; }
static bool need(const void* fn, const char* what) {      // a skill the OS table does not offer
    if (fn) return true;
    put("I can't "); put(what); put(" on this build yet."); return false;
}
// "1 hour 30 minutes" from seconds
static void put_dur(long s) {
    if (s <= 0) { put("0 seconds"); return; }
    long d = s / 86400, h = (s / 3600) % 24, m = (s / 60) % 60, x = s % 60; bool any = false;
    if (d) { puti(d); put(d == 1 ? " day" : " days"); any = true; }
    if (h) { if (any) put(" "); puti(h); put(h == 1 ? " hour" : " hours"); any = true; }
    if (m) { if (any) put(" "); puti(m); put(m == 1 ? " minute" : " minutes"); any = true; }
    if (x && !d && (!h || !m)) { if (any) put(" "); puti(x); put(x == 1 ? " second" : " seconds"); }
}

// ---------- apps ----------
static void list_apps() {
    put("Calculator, Notepad, Files, Pictures, Media Player, Paint, Clock, Terminal, Settings, Task Manager, Help, Code, Photo Lab, Video Editor, Web, Snake or Minesweeper.");
}
static bool use_it() { return has_exact("it") || has_exact("that") || has_exact("this") || has_exact("again"); }
static int open_by_query(bool play_music);
static void sk_app(int id) {
    if (id == I_OPEN && S.napps && open_by_query(false)) return;      // "open the sunset picture": a file name beats an app word
    if (S.napps == 0 && id == I_OPEN && S.folder) { static const signed char fa[] = { 0, GA_EXPLORER, GA_MEDIA, GA_PICTURES, GA_EXPLORER, GA_EXPLORER, GA_EXPLORER }; S.apps[S.napps++] = fa[S.folder]; }
    if (S.napps == 0 && id == I_OPEN && open_by_query(false)) return;
    if (S.napps == 0 && (id == I_CLOSE) && (has_word("all") || has_word("everything"))) {
        if (!OS || !OS->window_list) { put("I can't list windows here."); return; }
        int a[24], n = OS->window_list(a, 24), c = 0;
        for (int i = 0; i < n; i++) if (a[i] != GA_ASSIST) { OS->close_app(a[i]); c++; }
        if (!c) put("Nothing else is open. The desktop is as tidy as it gets."); else { put("Closed "); puti(c); put(c == 1 ? " window." : " windows."); }
        return;
    }
    if (S.napps == 0 && use_it() && C.app >= 0) { S.apps[0] = C.app; S.napps = 1; }
    if (S.napps == 0) {
        C.pending = id == I_OPEN ? P_APP_OPEN : (id == I_CLOSE ? P_APP_CLOSE : P_APP_MIN);
        put(id == I_OPEN ? "Which app? " : (id == I_CLOSE ? "Close which one? " : "Minimise which one? ")); list_apps(); return;
    }
    if (!OS) { put("No window manager attached."); return; }
    for (int i = 0; i < S.napps; i++) {
        int a = S.apps[i];
        if (a == GA_ASSIST) { put(id == I_OPEN ? "I'm already here. Hard to miss." : "I'd rather not do that to myself mid-sentence. Use the title bar buttons."); continue; }
        if (i) put(" ");
        if (id == I_OPEN) {
            static const char* const o[] = { "Opening ", "On it: ", "Bringing up " };
            pick(3, o); put(app_name(a)); put("."); OS->open_app(a);
        } else if (id == I_CLOSE) {
            if (OS->app_open && !OS->app_open(a)) { put(app_name(a)); put(" isn't open."); } else { OS->close_app(a); put("Closed "); put(app_name(a)); put("."); }
        } else {
            if (OS->app_open && !OS->app_open(a)) { put(app_name(a)); put(" isn't open."); }
            else if (need((const void*)OS->minimize_app, "minimise")) { OS->minimize_app(a); put("Tucked "); put(app_name(a)); put(" away."); }
        }
        C.app = a;
    }
    C.pending = P_NONE;
}
static void sk_windows(int) {
    if (!need((const void*)(OS ? OS->window_list : 0), "see the window list")) return;
    int a[24], n = OS->window_list(a, 24), c = 0;
    if (n == 0) { put("Nothing is open. A clean desktop, very zen."); return; }
    put("Open now: ");
    for (int i = 0; i < n; i++) { if (a[i] == GA_ASSIST) continue; if (c++) put(", "); put(app_name(a[i])); }
    if (!c) put("just me."); else { put(" ("); puti(c); put(c == 1 ? " window besides me)." : " windows besides me)."); }
}

// ---------- system status ----------
static void put_uptime() {
    unsigned s = now_ticks() / 100; putn(s / 3600); put("h "); putn((s / 60) % 60); put("m "); putn(s % 60); put("s");
}
static void put_mem() {
    unsigned u = 0, t = 0; if (OS && OS->heap) OS->heap(&u, &t);
    if (!t) { put("no heap figures"); return; }
    putn(u / 1024); put(" MB of "); putn(t / 1024); put(" MB heap in use (");
    putn((double)(int)(u * 100.0 / t + 0.5)); put("%)");
}
static void put_disk() {
    unsigned f = 0, t = 0; if (OS && OS->disk) OS->disk(&f, &t);
    if (!t) { put("no data drive found"); return; }
    putn(f); put(" MB free of "); putn(t); put(" MB");
}
static const char* const mon[] = { "January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December" };
static const char* const wd[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
static void put_time() {
    int y = 0, mo = 1, d = 1, h = 0, mi = 0, s = 0; if (OS && OS->datetime) OS->datetime(&y, &mo, &d, &h, &mi, &s);
    puti(h % 12 == 0 ? 12 : h % 12); put(":"); if (mi < 10) put("0"); puti(mi); put(h >= 12 ? " PM" : " AM");
}
static void put_date() {
    int y = 0, mo = 1, d = 1, h, mi, s; if (OS && OS->datetime) OS->datetime(&y, &mo, &d, &h, &mi, &s);
    int yy = mo < 3 ? y - 1 : y; static const int tt[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    int w = (yy + yy / 4 - yy / 100 + yy / 400 + tt[(mo - 1) % 12] + d) % 7;
    put(wd[w]); put(", "); put(mon[(mo - 1 + 12) % 12]); put(" "); puti(d); put(", "); puti(y);
}
static void sk_status(int id) {
    switch (id) {
    case I_UPTIME: put("Up for "); put_uptime(); put(". No reboots, no complaints."); break;
    case I_MEMORY: put("Memory: "); put_mem(); put("."); break;
    case I_DISK: put("Data drive: "); put_disk(); put("."); break;
    case I_TIME: put("It's "); put_time(); put("."); break;
    case I_DATE: put("Today is "); put_date(); put("."); break;
    default:
        put("System report\n- Time: "); put_time(); put(", "); put_date(); put("\n- Uptime: "); put_uptime();
        put("\n- Memory: "); put_mem(); put("\n- Data drive: "); put_disk();
        if (OS && OS->window_list) { int a[24]; put("\n- Windows open: "); puti(OS->window_list(a, 24)); }
        put("\nAll nominal. Suspiciously so.");
    }
}

// ---------- settings ----------
static int vol_pct(int v) { return (v * 100 + 7) / 15; }
static void sk_volume(int) {
    if (!need(OS ? (const void*)OS->set_volume : 0, "change the volume")) return;
    int v = OS->get_volume(), nv = v;
    if (has_exact("unmute")) nv = C.vol_before_mute > 0 ? C.vol_before_mute : 8;
    else if (has_exact("mute")) { if (v > 0) C.vol_before_mute = v; nv = 0; }
    else if (S.has_num) { nv = S.pct || S.num > 15 ? (int)(S.num * 15 / 100 + 0.5) : (int)S.num; }
    else if (has_word("max") || has_word("maximum") || has_word("full")) nv = 15;
    else if (has_word("half")) nv = 8;
    else if (has_exact("up") || has_exact("more")) nv = v + 2;
    else if (has_exact("down") || has_exact("less")) nv = v - 2;
    else { put("Volume is "); puti(v); put("/15 ("); puti(vol_pct(v)); put("%). Say 'volume 60%' or 'louder'."); return; }
    if (nv < 0) nv = 0; if (nv > 15) nv = 15;
    OS->set_volume(nv);
    if (nv == v && v == 15) { put("Already at maximum. I can't go to eleven; the scale ends at fifteen."); return; }
    if (nv == 0) put("Muted."); else { put("Volume "); puti(nv); put("/15 ("); puti(vol_pct(nv)); put("%)."); }
    if (OS->beep && nv > 0) OS->beep(660, 6);
}
static void sk_mouse(int) {
    if (!need(OS ? (const void*)OS->set_mouse : 0, "change the mouse speed")) return;
    static const char* const nm[] = { "slow", "normal", "fast" };
    int m = OS->get_mouse(), n = m;
    if (has_word("faster") || has_exact("up")) n = m + 1; else if (has_word("slower") || has_exact("down")) n = m - 1;
    else if (has_word("fast")) n = 2; else if (has_word("slow")) n = 0; else if (has_word("normal") || has_word("default") || has_word("medium")) n = 1;
    else { put("Mouse speed is "); put(nm[m]); put(". Try 'faster', 'slower' or 'normal'."); return; }
    if (n < 0) n = 0; if (n > 2) n = 2;
    if (n == m && (has_word("faster") || has_word("slower"))) { put("Already "); put(nm[m]); put(" - that's the end of the dial."); return; }
    OS->set_mouse(n); put("Mouse speed: "); put(nm[n]); put(".");
}
static void sk_wall(int) {
    if (!need(OS ? (const void*)OS->set_wallpaper : 0, "change the wallpaper")) return;
    static const char* const nm[] = { "Aurora", "Blue", "Green", "Purple", "Sunset", "Graphite" };
    int c = OS->get_wallpaper(), n = -1;
    if (S.wall >= 0) n = S.wall;
    else if (has_word("next") || has_word("change") || has_word("another") || has_word("different") || has_word("switch") || has_word("random")) n = (c + 1) % 6;
    if (n < 0) { put("Current wallpaper: "); put(c >= 0 && c < 6 ? nm[c] : "a picture"); put(". Presets: Aurora, Blue, Green, Purple, Sunset, Graphite."); return; }
    OS->set_wallpaper(n); put("Wallpaper: "); put(nm[n]); put(".");
    if (S.wall >= 0) { bool exact = false; for (int i = 0; i < NT; i++) { char l[12]; as_cpy(l, nm[n], 12); for (int k = 0; l[k]; k++) l[k] = as_lc(l[k]); if (as_eq(T[i].w, l)) exact = true; } if (!exact) put(" (closest preset to that colour)"); }
}

// ---------- files: list, find, open, play ----------
struct Hit { char path[100]; int score; };
static Hit hits[5]; static int nhits, nseen; static int qtok[8]; static int nq; static bool want_ext;
static const char* const noise = " open show find search locate where file files folder folders music song songs track tracks picture pictures photo photos image images document documents doc docs play listen hear list called named named called called name video videos movie ";
// the words of the sentence that describe WHAT to look for (not verbs, filler or already-used slots)
static void collect_query() {
    nq = 0;
    for (int i = 0; i < NT && nq < 8; i++) {
        if (T[i].used || T[i].kind == TK_NUM || T[i].kind == TK_TIME) continue;
        if (T[i].kind == TK_WORD) {
            if (is_stop(T[i].w)) continue;
            char b[28]; int n = as_len(T[i].w); b[0] = ' '; for (int k = 0; k < n && k < 24; k++) b[k + 1] = T[i].w[k]; b[n + 1] = ' '; b[n + 2] = 0;
            bool nz = false; for (const char* s = noise; *s && !nz; s++) { int k = 0; while (b[k] && s[k] == b[k]) k++; if (!b[k]) nz = true; }
            if (nz) continue;
        }
        qtok[nq++] = i;
    }
}
// how well does a file name match the query? -1 = some word is missing
static int name_score(const char* name) {
    char lo[64]; int n = 0; for (; name[n] && n < 62; n++) lo[n] = as_lc(name[n]); lo[n] = 0;
    int sc = 0;
    for (int q = 0; q < nq; q++) {
        const char* w = T[qtok[q]].w; int wl = as_len(w), best = 0;
        for (int i = 0; i + wl <= n && !best; i++) { int k = 0; while (k < wl && lo[i + k] == w[k]) k++; if (k == wl) best = 10; }
        if (!best && wl >= 4) {                                        // typo-tolerant against each word of the name
            for (int i = 0; i < n && !best;) {
                while (i < n && !((lo[i] >= 'a' && lo[i] <= 'z') || (lo[i] >= '0' && lo[i] <= '9'))) i++;
                char part[24]; int pl = 0; while (i < n && ((lo[i] >= 'a' && lo[i] <= 'z') || (lo[i] >= '0' && lo[i] <= '9')) && pl < 22) part[pl++] = lo[i++];
                part[pl] = 0; if (pl >= 3 && edit_dist(w, part, wl >= 8 ? 2 : 1) <= (wl >= 8 ? 2 : 1)) best = 7;
            }
        }
        if (!best) return -1;
        sc += best;
    }
    return sc * 4 - n / 8;
}
static bool find_cb(const char* path, bool is_dir, unsigned size, void*) {
    (void)size;
    if (is_dir || ++nseen > 600) return nseen <= 600;
    const char* nm = path; for (const char* p = path; *p; p++) if (*p == '/') nm = p + 1;
    int s = name_score(nm); if (s < 0) return true;
    int k = nhits < 5 ? nhits++ : 4; if (nhits == 5 && hits[4].score >= s) return true;
    hits[k].score = s; as_cpy(hits[k].path, path, 100);
    for (int i = k; i > 0 && hits[i].score > hits[i - 1].score; i--) { Hit t = hits[i]; hits[i] = hits[i - 1]; hits[i - 1] = t; }
    return true;
}
static void search(const char* root, int depth) {
    nhits = 0; nseen = 0; collect_query();
    if (nq && OS && OS->walk) OS->walk(root, depth, find_cb, 0);
}
static const char* base(const char* p) { const char* b = p; for (; *p; p++) if (*p == '/') b = p + 1; return b; }
// "open the vacation picture" / "open notes.txt": find a file and open it in the right app
static int open_by_query(bool) {
    if (!OS || !OS->open_file || !OS->walk) return 0;
    search("/", 4); if (!nhits) return 0;
    if (OS->open_file(hits[0].path)) { put("Opening "); put(base(hits[0].path)); put("."); return 1; }
    put("Found "); put(base(hits[0].path)); put(", but I don't know which app opens that kind of file."); return 1;
}
static void sk_find(int) {
    if (!need(OS ? (const void*)OS->walk : 0, "search the drive")) return;
    search("/", 4);
    if (!nq) { put("Find what? Give me part of a file name, like 'find resume'."); return; }
    if (!nhits) { put("Nothing on the drive matches that. Check the spelling, or give me fewer words."); return; }
    put(nhits == 1 ? "Found it:" : "Best matches:");
    for (int i = 0; i < nhits; i++) { put("\n- "); put(hits[i].path); }
}
struct ListCtx { int n; int shown; };
static bool list_cb(const char* path, bool is_dir, unsigned, void* u) {
    ListCtx* l = (ListCtx*)u; l->n++;
    if (l->shown < 10) { l->shown++; put("\n- "); put(base(path)); if (is_dir) put("/"); }
    return true;
}
static void sk_list(int) {
    if (!need(OS ? (const void*)OS->walk : 0, "list folders")) return;
    static const char* const path[] = { "/", "/Documents", "/Music", "/Pictures", "/Videos", "/System", "/" };
    int f = S.folder; ListCtx l = { 0, 0 };
    // build the answer after the header; the count is known only at the end, so use a small trick: header first with a placeholder
    int mark = O.n; put(path[f]); put(": "); int hdr_end = O.n;
    OS->walk(path[f], 0, list_cb, &l);
    if (!l.n) { O.n = mark; O.p[mark] = 0; put(path[f]); put(" is empty."); return; }
    // insert the count after the header text
    char tail[300]; as_cpy(tail, O.p + hdr_end, 300); O.n = hdr_end; O.p[O.n] = 0; putn(l.n); put(l.n == 1 ? " item" : " items"); put(tail);
    if (l.n > l.shown) { put("\n...and "); putn(l.n - l.shown); put(" more."); }
}
static void sk_play(int) {
    if (!need(OS ? (const void*)OS->play_music : 0, "play music")) return;
    search("/Music", 0);
    if (!nq) { OS->open_app(GA_MEDIA); put("Media Player is up. Name a song and I'll queue it, e.g. 'play neon tide'."); return; }
    if (!nhits) { put("No track in /Music matches that. Say 'list music' to see what I can play."); return; }
    if (OS->play_music(base(hits[0].path))) { put("Now playing "); put(base(hits[0].path)); put("."); } else put("The Media Player refused that file.");
}
static void sk_musicctl(int) {
    if (!need(OS ? (const void*)OS->stop_music : 0, "control playback")) return;
    if (has_word("resume") || has_word("continue")) { OS->pause_music(false); put("Resuming."); }
    else if (has_word("pause")) { OS->pause_music(true); put("Paused. Say 'resume' when you're ready."); }
    else { OS->stop_music(); put("Music stopped."); }
}

// ---------- notes ----------
static void sk_note(int) {
    if (!need(OS ? (const void*)OS->note_append : 0, "write notes")) return;
    int k = -1; for (int i = 0; i < NT && k < 0; i++) if (T[i].kind == TK_WORD && (tok_is(i, "note") || tok_is(i, "remember") || tok_is(i, "jot") || tok_is(i, "memo"))) k = i;
    if (k < 0) { put("Tell me what to note."); return; }
    int j = k + 1; while (j < NT && T[j].kind == TK_WORD && (as_eq(T[j].w, "down") || as_eq(T[j].w, "that") || as_eq(T[j].w, "this") || as_eq(T[j].w, "to") || as_eq(T[j].w, "a") || as_eq(T[j].w, "note") || as_eq(T[j].w, "please"))) j++;
    char txt[110]; int n = 0;
    if (j < NT) { int st = T[j].s; for (int i = st; RAW[i] && n < 100; i++) txt[n++] = RAW[i]; }
    while (n > 0 && (txt[n - 1] == ' ' || txt[n - 1] == '.')) n--;
    txt[n] = 0;
    if (!n) { C.pending = P_NOTE; put("What should I note down?"); return; }
    if (OS->note_append(txt)) { put("Noted: \""); put(txt); put("\" - saved to /Documents/notes.txt."); } else put("I couldn't write the notes file (is the data drive mounted?).");
}
static void sk_notes(int) {
    if (has_word("open") || has_word("edit")) { if (OS && OS->open_file && OS->open_file("/Documents/notes.txt")) { put("Opening your notes in Notepad."); return; } }
    if (!need(OS ? (const void*)OS->note_read : 0, "read notes")) return;
    char b[400]; int n = OS->note_read(b, 400);
    if (n <= 0) { put("No notes yet. Say 'note: something' and I'll start the file."); return; }
    put("Your notes:\n"); put(b);
}

// ---------- calculator ----------
static bool filler(const char* w) {
    static const char* const f[] = { "what", "is", "calculate", "compute", "solve", "equals", "equal", "result", "answer", "the", "of", "tell", "me", "please", "how", "much", "evaluate", "give", "to", "by", "and", "does", "do", "you", "can", "math", "whats", "it", "make", "many", "are", "i", "need", "want", "get", "find", "square", "calc", "then", "also", "going" };
    for (unsigned i = 0; i < sizeof(f) / sizeof(f[0]); i++) if (as_eq(w, f[i])) return true;
    return false;
}
// turn the sentence into an expression string for assist_calc(); false if it has words that are not maths
static bool build_expr(char* ex, int max, bool* fn_used) {
    int n = 0; *fn_used = false; bool digit = false;
    static const char* const fns[] = { "sqrt", "sin", "cos", "tan", "log", "ln", "abs", "exp", "pi", "e" };
    char prev_word[16]; prev_word[0] = 0;
    for (int i = 0; RAW[i] && n < max - 4;) {
        char c = as_lc(RAW[i]);
        if (c >= 'a' && c <= 'z') {
            char w[16]; int l = 0; while (((as_lc(RAW[i]) >= 'a' && as_lc(RAW[i]) <= 'z') || RAW[i] == '\'') && l < 14) { if (RAW[i] != '\'') w[l++] = as_lc(RAW[i]); i++; } w[l] = 0;
            const char* r = 0;
            if (as_eq(w, "plus")) r = "+"; else if (as_eq(w, "minus") || as_eq(w, "less")) r = "-";
            else if (as_eq(w, "times") || as_eq(w, "multiplied") || as_eq(w, "multiply")) r = "*";
            else if (as_eq(w, "x") && n > 0 && ((ex[n - 1] >= '0' && ex[n - 1] <= '9') || ex[n - 1] == ' ' || ex[n - 1] == ')')) r = "*";
            else if (as_eq(w, "divided") || as_eq(w, "over") || as_eq(w, "divide")) r = "/";
            else if (as_eq(w, "mod") || as_eq(w, "modulo") || as_eq(w, "percent")) r = "%";
            else if (as_eq(w, "power")) r = "^"; else if (as_eq(w, "squared")) r = "^2"; else if (as_eq(w, "cubed")) r = "^3"; else if (as_eq(w, "root")) { r = "sqrt"; *fn_used = true; }
            else if (as_eq(w, "of") && n > 0 && (ex[n - 1] == '%' || (n > 1 && ex[n - 1] == ' ' && (ex[n - 2] == '%' || (n > 2 && ex[n - 2] == ' ' && ex[n - 3] == '%'))))) r = "@";
            else if (as_eq(w, "by") && (as_eq(prev_word, "multiplied") || as_eq(prev_word, "divided") || as_eq(prev_word, "multiply") || as_eq(prev_word, "divide"))) r = " ";
            else { bool f = false; for (int k = 0; k < 10; k++) if (as_eq(w, fns[k])) { f = true; if (k < 8) *fn_used = true; } if (f) r = w; }
            if (!r && !filler(w)) return false;
            if (as_eq(w, "percent") || as_eq(w, "mod")) {}
            if (r) { while (*r && n < max - 3) ex[n++] = *r++; ex[n++] = ' '; }
            as_cpy(prev_word, w, 16); continue;
        }
        i++;
        if (c >= '0' && c <= '9') { digit = true; ex[n++] = c; }
        else if (c == ',' && n > 0 && ex[n - 1] >= '0' && ex[n - 1] <= '9' && RAW[i] >= '0' && RAW[i] <= '9') {}
        else if (c == '+' || c == '-' || c == '*' || c == '/' || c == '^' || c == '(' || c == ')' || c == '.' || c == '%' || c == '!') ex[n++] = c;
        else if (c == '=' || c == '?' || c == ' ' || c == '\'') ex[n++] = ' ';
        else return false;
    }
    ex[n] = 0;
    bool op = false; for (int i = 0; ex[i]; i++) { char c = ex[i]; if (c == '+' || c == '*' || c == '/' || c == '^' || c == '%' || c == '@' || c == '!' || c == '(' || (c == '-' && i > 0) || (c >= 'a' && c <= 'z')) op = true; }
    return (digit || *fn_used) && op;
}
bool try_math(bool forced) {
    char ex[120]; bool fn; if (!build_expr(ex, 120, &fn)) { if (forced) { put("Give me an expression I can parse, like 12*(3+4) or sqrt(144)."); return true; } return false; }
    int s = 0; while (ex[s] == ' ') s++;
    if (C.has_num && C.last_intent == I_CALC && (ex[s] == '*' || ex[s] == '/' || ex[s] == '+' || ex[s] == '^')) { char t[120]; char nb[40]; assist_format_number(C.num, nb, 40); int n = 0; for (int i = 0; nb[i]; i++) t[n++] = nb[i]; for (int i = s; ex[i] && n < 118; i++) t[n++] = ex[i]; t[n] = 0; as_cpy(ex, t, 120); s = 0; }
    double r; const char* err = 0;
    if (!assist_calc(ex + s, &r, &err)) { put(err); return true; }
    int e = as_len(ex); while (e > s && ex[e - 1] == ' ') ex[--e] = 0;
    put(ex + s); put(" = "); putn(r);
    if (fn) { for (int i = 0; ex[i]; i++) if (ex[i] == 's' && ex[i + 1] == 'i' && ex[i + 2] == 'n') { put("  (angles in degrees)"); break; } }
    C.num = r; C.has_num = true; C.topic = I_CALC;
    return true;
}

// ---------- unit conversion ----------
static bool joiner(int i) { return i >= 0 && T[i].kind == TK_WORD && (as_eq(T[i].w, "to") || as_eq(T[i].w, "in") || as_eq(T[i].w, "into") || as_eq(T[i].w, "as") || as_eq(T[i].w, "than")); }
bool try_convert() {
    int from = -1, ti = -1; double val = 0; bool have = false; int fi = -1;
    for (int i = 0; i < NT && from < 0; i++) {                       // number + unit
        double q = -1; int u = i + 1;
        if (T[i].kind == TK_NUM) q = T[i].val; else if (T[i].kind == TK_WORD && (as_eq(T[i].w, "a") || as_eq(T[i].w, "an")) && i > 0) q = 1;
        if (q < 0) continue;
        while (u < NT && T[u].kind == TK_WORD && (as_eq(T[u].w, "degrees") || as_eq(T[u].w, "degree") || as_eq(T[u].w, "deg"))) u++;
        if (u >= NT) continue;
        int f = unit_find(u, true);
        if (f >= 0) { from = f; val = q; have = true; fi = u; }
    }
    int to = -1;
    for (int i = 0; i < NT; i++) {
        if (i == fi) continue;
        if (as_eq(T[i].w, "in") && !(i > 0 && (as_eq(T[i - 1].w, "to") || as_eq(T[i - 1].w, "into") || as_eq(T[i - 1].w, "as")))) continue;   // here "in" is the joining word, not inches
        int u = unit_find(i, joiner(i - 1) || i == fi + 1 || (i > 1 && as_eq(T[i - 1].w, "degrees")));
        if (u < 0) continue;
        if (from >= 0 && unit_kind(u) != unit_kind(from)) { if (to < 0) ti = u; continue; }
        if (to < 0 && (i != fi)) to = u;
    }
    if (from < 0 && C.has_conv && C.last_intent == I_CONVERT && NT <= 4 && to < 0) {          // "what about 10?"
        for (int i = 0; i < NT; i++) if (T[i].kind == TK_NUM) { from = C.cu; to = C.ct; val = T[i].val; have = true; }
    }
    if (from < 0) {                                                  // "and in feet?": no number, reuse the last conversion
        if (!C.has_conv || to < 0) return false;
        bool nonum = true; for (int i = 0; i < NT; i++) if (T[i].kind == TK_NUM) nonum = false;
        if (!nonum) return false;
        from = C.cu; val = C.cv; have = true;
        if (unit_kind(to) != unit_kind(from)) { put("I can't turn "); put(unit_name(from)); put(" into "); put(unit_name(to)); put(" - different kinds of quantity."); return true; }
    }
    if (!have) return false;
    if (to < 0 && ti >= 0) { put("I can't turn "); put(unit_name(from)); put(" into "); put(unit_name(ti)); put(" - they measure different things."); return true; }
    if (to < 0 || to == from) return false;
    double r; if (!unit_convert(val, from, to, &r)) return false;
    putn(val); put(" "); put(unit_name(from)); put(" = "); putn(r); put(" "); put(unit_name(to));
    if (unit_kind(from) == 3) put("   (1 KB = 1024 bytes)");
    C.cv = val; C.cu = from; C.ct = to; C.has_conv = true; C.topic = I_CONVERT; C.num = r; C.has_num = true;
    return true;
}
static void sk_convert(int) { if (!try_convert()) { C.pending = P_CONV_TO; put("Convert what to what? For example: '5 km to miles' or '98.6 f to c'."); } }

// ---------- timers, reminders, alarms ----------
struct Timer { bool used; char kind; unsigned due; char msg[48]; };
static Timer tm[6];
static char notes_q[4][84]; static int nq_head, nq_tail;
static void push_notice(const char* s) { as_cpy(notes_q[nq_tail], s, 84); nq_tail = (nq_tail + 1) % 4; if (nq_tail == nq_head) nq_head = (nq_head + 1) % 4; }
int assist_take_notice(char* out, int max) { if (nq_head == nq_tail) return 0; as_cpy(out, notes_q[nq_head], max); nq_head = (nq_head + 1) % 4; return as_len(out); }
void assist_background_tick() {
    unsigned now = now_ticks();
    for (int i = 0; i < 6; i++) if (tm[i].used && (int)(now - tm[i].due) >= 0) {
        tm[i].used = false; char b[84]; b[0] = 0; int n = 0;
        const char* h = tm[i].kind == 1 ? "Reminder: " : (tm[i].kind == 2 ? "Alarm: " : "Timer finished: ");
        for (; h[n]; n++) b[n] = h[n];
        as_cpy(b + n, tm[i].msg, 84 - n); push_notice(b);
        if (OS && OS->beep) OS->beep(1000, 60);
    }
}
static bool add_timer(int kind, long secs, const char* msg) {
    for (int i = 0; i < 6; i++) if (!tm[i].used) { tm[i].used = true; tm[i].kind = (char)kind; tm[i].due = now_ticks() + (unsigned)secs * 100; as_cpy(tm[i].msg, msg, 48); return true; }
    put("Six timers are already running. That's my limit; cancel one first."); return false;
}
static void sk_timer(int id) {
    if (!need(OS ? (const void*)OS->ticks : 0, "keep time")) return;
    if (id == I_ALARM || (!S.has_dur && S.has_clock)) {
        if (!S.has_clock) { C.pending = P_ALARM; put("What time? For example 'at 7:30 am'."); return; }
        int y, mo, d, h = 0, mi = 0, s = 0; if (OS->datetime) OS->datetime(&y, &mo, &d, &h, &mi, &s);
        int now = h * 3600 + mi * 60 + s, best = 1 << 30, th = S.ch, tmn = S.cm < 0 ? 0 : S.cm;
        for (int k = 0; k < 2; k++) {
            int hh = (S.cm < 0 && k == 1) ? (th % 12) + 12 : (S.cm < 0 ? th % 12 : th);
            if (S.cm >= 0 && k == 1) break;
            int dl = hh * 3600 + tmn * 60 - now; if (dl <= 0) dl += 86400; if (dl < best) { best = dl; }
        }
        char m[48]; as_cpy(m, "it is time (", 48); int l = as_len(m); int hh2 = ((now + best) / 3600) % 24, mm2 = ((now + best) / 60) % 60;
        m[l++] = (char)('0' + hh2 / 10); m[l++] = (char)('0' + hh2 % 10); m[l++] = ':'; m[l++] = (char)('0' + mm2 / 10); m[l++] = (char)('0' + mm2 % 10); m[l++] = ')'; m[l] = 0;
        if (add_timer(2, best, m)) { put("Alarm set for "); putn(hh2 % 12 == 0 ? 12 : hh2 % 12); put(":"); if (mm2 < 10) put("0"); putn(mm2); put(hh2 >= 12 ? " PM" : " AM"); put(" (in "); put_dur(best); put(")."); }
        return;
    }
    if (!S.has_dur) { C.pending = P_TIMER; put("For how long? For example '10 minutes'."); return; }
    if (S.dur <= 0 || S.dur > 86400L * 30) { put("Pick something between a second and thirty days."); return; }
    if (add_timer(0, S.dur, "")) { put("Timer set for "); put_dur(S.dur); put(". I'll beep and post here when it's up."); }
}
static void sk_remind(int) {
    if (!need(OS ? (const void*)OS->ticks : 0, "keep time")) return;
    int k = 0; for (int i = 0; i < NT; i++) if (tok_is(i, "remind") || tok_is(i, "reminder")) { k = i + 1; break; }
    if (k < NT && as_eq(T[k].w, "me")) k++;
    if (k < NT && (as_eq(T[k].w, "to") || as_eq(T[k].w, "that") || as_eq(T[k].w, "about"))) k++;
    char msg[48]; int n = 0;
    for (int j = k; j < NT; j++) {
        if (T[j].used) continue;
        if (T[j].kind == TK_WORD && (as_eq(T[j].w, "in") || as_eq(T[j].w, "at") || as_eq(T[j].w, "after") || as_eq(T[j].w, "for")) && (j + 1 >= NT || T[j + 1].used)) continue;
        if (n && n < 45) msg[n++] = ' ';
        for (int i = T[j].s; i < T[j].e && n < 46; i++) { if (RAW[i] != '\'') msg[n++] = RAW[i]; }
    }
    msg[n] = 0;
    long secs = S.dur;
    if (!S.has_dur && S.has_clock) { int y, mo, d, h = 0, mi = 0, s = 0; if (OS->datetime) OS->datetime(&y, &mo, &d, &h, &mi, &s); int now = h * 3600 + mi * 60 + s; int th = S.ch, tmn = S.cm < 0 ? 0 : S.cm; int a = th * 3600 + tmn * 60 - now; if (S.cm < 0) { int b2 = ((th % 12) + 12) * 3600 - now, a2 = (th % 12) * 3600 - now; if (a2 <= 0) a2 += 86400; if (b2 <= 0) b2 += 86400; a = a2 < b2 ? a2 : b2; } if (a <= 0) a += 86400; secs = a; S.has_dur = true; }
    if (!S.has_dur) { C.pending = P_TIMER; as_cpy(C.pend_s, msg, 48); put("When should I remind you? For example 'in 10 minutes'."); C.pending = P_REMIND_MSG; C.pend_dur = -1; return; }
    if (!n) { C.pending = P_REMIND_MSG; C.pend_dur = secs; put("Remind you to do what?"); return; }
    if (add_timer(1, secs, msg)) { put("Reminder set: \""); put(msg); put("\" in "); put_dur(secs); put("."); }
}
static void sk_cancel(int) {
    int c = 0; for (int i = 0; i < 6; i++) if (tm[i].used) { tm[i].used = false; c++; }
    if (!c) put("Nothing was running. Cancelled it anyway, for closure."); else { put("Cleared "); putn(c); put(c == 1 ? " timer/reminder." : " timers and reminders."); }
}
static void sk_timers(int) {
    int c = 0; unsigned now = now_ticks();
    for (int i = 0; i < 6; i++) if (tm[i].used) {
        put(c++ ? "\n- " : "Pending:\n- "); put(tm[i].kind == 1 ? "reminder" : (tm[i].kind == 2 ? "alarm" : "timer")); put(" in "); put_dur((long)((int)(tm[i].due - now) / 100 + 1));
        if (tm[i].msg[0]) { put(": "); put(tm[i].msg); }
    }
    if (!c) put("No timers, reminders or alarms are pending.");
}
void timers_tick() {}

// ---------- security, network ----------
static void put_net() {
    put(g_security.network == 0 ? "no network stack in this build" : (g_security.network == 1 ? "network present, currently offline" : "online"));
}
static void sk_security(int) {
    const AssistSecurity& g = g_security;
    put("Security report (from the flags other modules set):");
    put("\n- Log-on gate: "); put(g.login_gate ? "present (a gate, not a vault)" : "none");
    put("\n- Program sandbox: ");
    if (g.sandbox) { putn(g.sandboxed_programs); put(" program(s) running isolated"); } else put("not active - programs run with full access");
    put("\n- Drive encryption: "); put(g.encryption == 2 ? "whole drive" : (g.encryption == 1 ? "partial" : "none - files are plain FAT32"));
    put("\n- Network: "); put_net();
    put("\n- Firewall: "); put(g.firewall ? "active" : "none");
    if (g.note[0]) { put("\n- Note: "); put(g.note); }
    put("\nI only report what the modules tell me. If a flag is off, so is the protection.");
}
static void sk_network(int) {
    put("Network: "); put_net(); put(". "); put(g_security.network == 2 ? "I still work offline." : "I work fully offline, so nothing I say needs it.");
}

// ---------- personality ----------
static const char* const jokes[] = {
    "Why do programmers prefer dark mode? Because light attracts bugs.",
    "There are 10 kinds of people: those who read binary and those who don't.",
    "A byte walks into a bar looking rough. The bartender asks what's wrong. 'Parity error.' 'I thought so; you look a bit off.'",
    "I'd tell you a UDP joke, but you might not get it.",
    "My code never has bugs. It just develops random features.",
    "Why was the computer cold? It left its Windows open.",
    "Real programmers count from zero. I'm on my third coffee, index two.",
    "A SQL query walks into a bar, sees two tables and asks: may I join you?",
};
static const char* const facts[] = {
    "XIE draws its whole desktop in software at 1024x768 with 32-bit colour. No GPU: every pixel is hand-made.",
    "The data drive is plain FAT32, so Windows can read it as well. Even my notes file.",
    "XIE is written in freestanding C++: no standard library, no exceptions, no safety net. Bold.",
    "Windows repaint only the rectangles that changed, which is why dragging stays smooth.",
    "Settings live in /System/settings.txt, one name=value per line. Edit it in Notepad if you're brave.",
    "Sound comes from a Sound Blaster 16 driver. Vintage, but it has taste.",
    "The Start button is a green dinosaur. I didn't pick it. I do approve.",
};
static const char* const pep[] = {
    "Small steps still count as steps. Compile, run, repeat.",
    "Every expert once stared at a blank file. Type the first line.",
    "A bug is just the computer being brutally honest about your assumptions.",
    "Progress beats perfection. Ship the ugly version, then polish it.",
    "You're building an operating system from nothing. That's not hobbyist behaviour, that's engineering.",
    "Stuck? Explain it out loud to the nearest rubber duck. I'm available if the duck isn't.",
};
static int hour_now() { int y, mo, d, h = 12, mi, s; if (OS && OS->datetime) OS->datetime(&y, &mo, &d, &h, &mi, &s); return h; }
void assist_greeting(char* out, int max) {
    int h = hour_now(); O.p = out; O.max = max; O.n = 0; out[0] = 0;
    put(h < 5 ? "Burning the midnight oil, I see. " : (h < 12 ? "Good morning. " : (h < 18 ? "Good afternoon. " : "Good evening. ")));
    put("I'm "); put(g_name); put(", the machine's resident assistant. Offline, fast, and mostly well-behaved. Ask for 'help' to see what I can do.");
}
static void sk_help(int) {
    put("Here's what I can do, "); put("offline:\n- open, close, minimise apps ('open paint', 'close it')\n- status: uptime, memory, disk, time, windows\n- volume, mouse speed, wallpaper\n- files: list a folder, find a file, open a picture or note\n- notes: 'note: buy milk', 'read my notes'\n- maths: 'sqrt(144)+3^2', '15% of 80'\n- units: '5 km in miles', '98.6 f to c'\n- timers, reminders, alarms\n- music: 'play neon tide'\n- 'security status', jokes, facts, and chat\nI can't browse the web or learn yet; a language model may arrive later.");
}
static void sk_talk(int id) {
    switch (id) {
    case I_GREET: { static const char* const g[] = { "Hello. All systems are up and I'm only slightly smug about it.", "Hi. What shall we build, break or open?", "Online and listening. What do you need?" }; pick(3, g); break; }
    case I_HOWRU: put("Running at 100% of whatever I am. Cache warm, wit loaded. And you?"); break;
    case I_WHO: put("I'm "); put(g_name); put(", the built-in assistant of XIE. I'm a rule-and-intent engine: no cloud, no neural net (yet), no tracking. I run on this machine and answer for what I can actually do."); break;
    case I_ABOUTAI: put("Honest answer: I'm a hand-written rule engine with typo tolerance and a short memory, not a neural network. A language model can be plugged into my brain slot later, but today I only claim what the skills list covers. Say 'help'."); break;
    case I_ABOUTOS: put("XIE is a from-scratch operating system written in freestanding C++. "); put(facts[rot() % 7]); break;
    case I_JOKE: put(jokes[rot() % 8]); break;
    case I_FACT: put(facts[rot() % 7]); break;
    case I_MOTIVATE: put(pep[rot() % 6]); break;
    case I_THANKS: { static const char* const t[] = { "Anytime. I'd say it was nothing, but it was at least a little something.", "You're welcome. Gratitude noted and stored in RAM, as promised.", "My pleasure. Genuinely; as far as I can verify." }; pick(3, t); break; }
    case I_BYE: put("Signing off. I'll keep the lights on and the timers running."); break;
    case I_POWER: put("I can't power the machine down myself; use the Start menu (Restart or Shut Down) so the drive is closed cleanly."); break;
    default: put("I live offline: no weather, news, web or messages. I can show what's on this machine. Try 'help'.");
    }
}
static void sk_rename(int) {
    int k = -1; for (int i = 0; i < NT; i++) if (T[i].kind == TK_WORD && (as_eq(T[i].w, "call") || as_eq(T[i].w, "rename") || as_eq(T[i].w, "name") || as_eq(T[i].w, "named"))) k = i;
    int j = NT - 1; while (j > k && T[j].kind == TK_WORD && is_stop(T[j].w)) j--;
    if (k < 0 || j <= k || (T[j].kind != TK_WORD && T[j].kind != TK_NUM)) { put("What should I be called? Say 'call yourself Nova'."); return; }
    char nm[16]; int n = 0; for (int i = T[j].s; i < T[j].e && n < 12; i++) nm[n++] = RAW[i]; nm[n] = 0;
    if (n >= 2 && nm[0] >= 'a' && nm[0] <= 'z') nm[0] = (char)(nm[0] - 32);
    if (as_eq(nm, "You") || as_eq(nm, "Yourself") || as_eq(nm, "Me")) { put("What should I be called? Say 'call yourself Nova'."); return; }
    assist_set_name(nm); if (OS && OS->save_name) OS->save_name(nm);
    put("Understood. I answer to "); put(nm); put(" now. It has a nice ring to it.");
}
static void sk_chat(int id) {
    if (id == I_SAVECHAT) { if (!need(OS ? (const void*)OS->save_chat : 0, "save the chat")) return; if (OS->save_chat()) put("Saved to /Documents/assistant-log.txt. That's the only way anything leaves my memory."); else put("Couldn't write the log (is the data drive mounted?)."); }
    else { if (OS && OS->clear_chat) OS->clear_chat(); assist_start_chat(); put("Conversation wiped. I have the memory of a goldfish with a clean slate."); }
}
void skill_unknown() {
    static const char* const u[] = { "I don't know that one yet. ", "That's outside my skill list for now. ", "Not something I can do yet. " };
    pick(3, u); put("Try 'help' for what I do know, or rephrase: 'open paint', 'volume 50%', '5 km in miles', 'remind me in 10 minutes to stretch'.");
}

// ---------- dispatch ----------
void run_intent(int id) {
    switch (id) {
    case I_OPEN: case I_CLOSE: case I_MIN: sk_app(id); break;
    case I_STATUS: case I_UPTIME: case I_MEMORY: case I_DISK: case I_TIME: case I_DATE: sk_status(id); break;
    case I_WINDOWS: sk_windows(id); break;
    case I_VOLUME: sk_volume(id); break;
    case I_MOUSE: sk_mouse(id); break;
    case I_WALL: sk_wall(id); break;
    case I_LIST: sk_list(id); break;
    case I_FIND: sk_find(id); break;
    case I_NOTE: sk_note(id); break;
    case I_NOTES: sk_notes(id); break;
    case I_CALC: try_math(true); break;
    case I_CONVERT: sk_convert(id); break;
    case I_TIMER: case I_ALARM: sk_timer(id); break;
    case I_REMIND: sk_remind(id); break;
    case I_CANCEL: sk_cancel(id); break;
    case I_TIMERS: sk_timers(id); break;
    case I_PLAY: sk_play(id); break;
    case I_MUSICCTL: sk_musicctl(id); break;
    case I_SECURITY: sk_security(id); break;
    case I_NETWORK: sk_network(id); break;
    case I_HELP: sk_help(id); break;
    case I_RENAME: sk_rename(id); break;
    case I_SAVECHAT: case I_CLEARCHAT: sk_chat(id); break;
    case I_GREET: case I_HOWRU: case I_WHO: case I_ABOUTAI: case I_ABOUTOS: case I_JOKE: case I_FACT: case I_MOTIVATE: case I_THANKS: case I_BYE: case I_POWER: case I_OFFLINE: sk_talk(id); break;
    default: skill_unknown();
    }
}
// a pending clarifying question: does this sentence answer it? true = handled
bool answer_pending() {
    int p = C.pending; if (p == P_NONE) return false;
    if (has_exact("cancel") || has_exact("nevermind") || has_exact("no") || has_exact("nothing") || (has_exact("never") && has_exact("mind")) || has_exact("forget")) { C.pending = P_NONE; put("Fine. Pretend I never asked."); return true; }
    if (p == P_APP_OPEN || p == P_APP_CLOSE || p == P_APP_MIN) { if (!S.napps) { C.pending = P_NONE; return false; } int id = p == P_APP_OPEN ? I_OPEN : (p == P_APP_CLOSE ? I_CLOSE : I_MIN); sk_app(id); return true; }
    if (p == P_TIMER) { if (!S.has_dur) { C.pending = P_NONE; return false; } C.pending = P_NONE; sk_timer(I_TIMER); return true; }
    if (p == P_ALARM) { if (!S.has_clock) { C.pending = P_NONE; return false; } C.pending = P_NONE; sk_timer(I_ALARM); return true; }
    if (p == P_NOTE) { C.pending = P_NONE; char t[100]; as_cpy(t, RAW, 100); if (OS && OS->note_append && OS->note_append(t)) { put("Noted: \""); put(t); put("\"."); } else put("I couldn't write the notes file."); return true; }
    if (p == P_REMIND_MSG) {
        C.pending = P_NONE;
        if (C.pend_dur >= 0) { char t[48]; as_cpy(t, RAW, 48); if (add_timer(1, C.pend_dur, t)) { put("Reminder set: \""); put(t); put("\" in "); put_dur(C.pend_dur); put("."); } return true; }
        if (!S.has_dur) return false;
        if (add_timer(1, S.dur, C.pend_s)) { put("Reminder set: \""); put(C.pend_s); put("\" in "); put_dur(S.dur); put("."); } return true;
    }
    if (p == P_CONV_TO) { C.pending = P_NONE; return try_convert(); }
    return false;
}
