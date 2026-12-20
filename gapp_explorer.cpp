// XIE Files: an Explorer-style file manager for the FAT32 data drive.
//   - left: places (the drive, Music, Videos, Pictures, Documents)   - right: the folder list (name, date, type, size)
//   - toolbar: New folder, Rename, Delete, Copy, Cut, Paste        - double-click or Enter opens, Backspace goes up
//   - drag a row onto a folder (in the list or in "Places") to move it
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_fat.h"
#include "gfx_vista.h"
#include "gfx_assets.h"

extern volatile unsigned int ticks;

// ---------- layout (all numbers are pixels, relative to the top-left of the client area) ----------
static int CW = 780, CH = 500;                 // client size: changes when the window is maximised or resized
#define NAV_H 36
#define TOOL_Y 36
#define TOOL_H 30
#define BODY_Y 66
#define PLACES_W 150
#define HEAD_H 22
#define ROW_H 22
#define LIST_X PLACES_W
#define LIST_Y (BODY_Y + HEAD_H)
#define STATUS_H 24
#define LIST_BOTTOM (CH - STATUS_H)
#define VIS ((LIST_BOTTOM - LIST_Y) / ROW_H)
#define COL_DATE 300
#define COL_TYPE 420
#define COL_SIZE 540
#define MAXI 256

static FatEntry items[MAXI];        // the folder being shown
static int ord[MAXI];               // display order (folders first, then by name)
static int nitems = 0;
static int sel = -1, scroll = 0;    // selected row (position in ord), first visible row

// the path to the current folder: a stack of folder clusters and names
static unsigned int stk_c[12];
static char stk_n[12][32];
static int depth = 0;               // 0 = root of the drive

// clipboard for Copy / Cut / Paste
static FatEntry clip;
static int clip_mode = 0;           // 0 empty, 1 copy, 2 cut

// text prompt (new folder / rename) and delete confirmation
static int prompt = 0;              // 0 none, 1 new folder, 2 rename, 3 confirm delete
static char pbuf[64];
static int plen = 0;

static char msg[64];                // message in the status bar
static unsigned int last_click_tick = 0;
static int last_click_row = -2;
static int drag_row = -1, drag_x = 0, drag_y = 0;
static bool dragging = false;
static unsigned int free_kb = 0, total_kb = 0;
static bool space_dirty = true;

// ---------- small helpers ----------
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scpy(char* d, const char* s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static void sapp(char* d, const char* s, int n) { int l = slen(d); scpy(d + l, s, n - l); }
static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }
static int cmp_nocase(const char* a, const char* b) {
    while (*a && lower(*a) == lower(*b)) { a++; b++; }
    return (unsigned char)lower(*a) - (unsigned char)lower(*b);
}
static bool has_ext(const char* name, const char* ext) {
    int a = slen(name), b = slen(ext);
    if (a < b) return false;
    for (int i = 0; i < b; i++) if (lower(name[a - b + i]) != ext[i]) return false;
    return true;
}
static void say(const char* t) { scpy(msg, t, 64); }
static int num_str(char* out, unsigned int v) {
    char t[12]; int n = 0, l = 0;
    if (!v) t[n++] = '0';
    while (v) { t[n++] = (char)('0' + v % 10); v /= 10; }
    while (n) out[l++] = t[--n];
    out[l] = 0;
    return l;
}
static void size_str(char* out, unsigned int bytes) {
    int n;
    if (bytes < 1024) { n = num_str(out, bytes); scpy(out + n, " bytes", 8); return; }
    if (bytes < 1024 * 1024) { n = num_str(out, (bytes + 1023) / 1024); scpy(out + n, " KB", 4); return; }
    unsigned int tenths = (bytes / 1024) * 10 / 1024;               // megabytes with one decimal (32-bit maths only)
    n = num_str(out, tenths / 10);
    if (bytes < 100u * 1024 * 1024) { out[n++] = '.'; out[n++] = (char)('0' + tenths % 10); }
    scpy(out + n, " MB", 4);
}
static void kb_str(char* out, unsigned int kb) {
    int n;
    if (kb >= 1024 * 10) { n = num_str(out, kb / 1024); scpy(out + n, " MB", 4); }
    else { n = num_str(out, kb); scpy(out + n, " KB", 4); }
}

static unsigned int cur_dir() { return depth == 0 ? fat_root() : stk_c[depth - 1]; }

static void build_path(char* out, int n) {
    out[0] = 0;
    sapp(out, fat_label()[0] ? fat_label() : "XIE Drive", n);
    for (int i = 0; i < depth; i++) { sapp(out, " > ", n); sapp(out, stk_n[i], n); }
}

static void reload() {
    nitems = fat_list(cur_dir(), items, MAXI);
    for (int i = 0; i < nitems; i++) ord[i] = i;
    for (int i = 1; i < nitems; i++) {                              // insertion sort: folders first, then by name
        int v = ord[i], j = i - 1;
        while (j >= 0) {
            const FatEntry& a = items[ord[j]]; const FatEntry& b = items[v];
            bool da = (a.attr & FAT_DIR) != 0, db = (b.attr & FAT_DIR) != 0;
            bool after = (da == db) ? cmp_nocase(a.name, b.name) > 0 : (!da && db);
            if (!after) break;
            ord[j + 1] = ord[j]; j--;
        }
        ord[j + 1] = v;
    }
    if (sel >= nitems) sel = nitems - 1;
    if (scroll > 0 && scroll + VIS > nitems) scroll = nitems - VIS > 0 ? nitems - VIS : 0;
}
static void refresh_space() {
    total_kb = fat_total_kb();
    free_kb = total_kb < 4u * 1024 * 1024 ? fat_free_kb() : 0;      // scanning a huge FAT would take seconds: skipped above 4 GB
    space_dirty = false;
}
static void go_root() { depth = 0; sel = -1; scroll = 0; reload(); }
static void enter(const FatEntry& e) {
    if (depth >= 12) { say("Folders are nested too deeply"); return; }
    stk_c[depth] = e.cluster; scpy(stk_n[depth], e.name, 32); depth++;
    sel = -1; scroll = 0; reload();
}
static void go_up() { if (depth > 0) { depth--; sel = -1; scroll = 0; reload(); } }
static bool go_path(const char* path) {                             // "/Music" from the Places list
    FatEntry e;
    go_root();
    int i = 0;
    while (path[i]) {
        while (path[i] == '/') i++;
        if (!path[i]) break;
        char part[32]; int n = 0;
        while (path[i] && path[i] != '/' && n < 31) part[n++] = path[i++];
        part[n] = 0;
        if (!fat_find(cur_dir(), part, &e) || !(e.attr & FAT_DIR)) { go_root(); return false; }
        enter(e);
    }
    return true;
}
static void show_sel() {
    if (sel < 0) return;
    if (sel < scroll) scroll = sel;
    if (sel >= scroll + VIS) scroll = sel - VIS + 1;
}

// full path of an entry in the folder being shown ("/Music/song.wav")
static void build_file_path(const FatEntry& e, char* out) {
    out[0] = '/'; out[1] = 0;
    for (int i = 0; i < depth; i++) { sapp(out, stk_n[i], 128); sapp(out, "/", 128); }
    sapp(out, e.name, 128);
}

// ---------- opening files ----------
static void open_entry(const FatEntry& e) {
    if (e.attr & FAT_DIR) { enter(e); return; }
    if (has_ext(e.name, ".wav") || has_ext(e.name, ".xvd")) { media_request_file(e.name); gwin_open(GA_MEDIA); return; }
    if (has_ext(e.name, ".bmp") || has_ext(e.name, ".jpg") || has_ext(e.name, ".jpeg")) { { char dp[128]; dp[0] = '/'; dp[1] = 0; for (int i = 0; i < depth; i++) { if (i) sapp(dp, "/", 128); sapp(dp, stk_n[i], 128); } pictures_request_file(e.dir, e.name, dp); gwin_open(GA_PICTURES); return; } }
    static const char* const text_ext[] = { ".txt", ".md", ".c", ".cpp", ".h", ".asm", ".py", ".log", ".ini", ".cfg", ".json", ".csv", ".html", ".css", ".js", ".sh", ".bat", ".ps1", ".xml", ".yml", 0 };
    for (int i = 0; text_ext[i]; i++) if (has_ext(e.name, text_ext[i])) {
        char p[128]; build_file_path(e, p);
        notepad_request_file(p); gwin_open(GA_NOTEPAD); return;
    }
    say("There is no app for this kind of file yet");
}

// ---------- actions ----------
static void after_change(const char* ok) {
    reload(); space_dirty = true; say(ok);
}
static void unique_name(unsigned int dir, const char* base, char* out) {          // "name", "name - Copy", "name - Copy 2" ...
    FatEntry t;
    scpy(out, base, 64);
    if (!fat_find(dir, out, &t)) return;
    for (int k = 1; k < 100; k++) {
        out[0] = 0;
        char tail[24] = " - Copy";
        if (k > 1) { sapp(tail, " ", 24); num_str(tail + slen(tail), (unsigned)k); }
        // keep the extension at the end: "song - Copy.wav"
        int dot = -1;
        for (int i = slen(base) - 1; i > 0; i--) if (base[i] == '.') { dot = i; break; }
        char stem[64]; scpy(stem, base, 64);
        if (dot > 0 && !(0)) stem[dot] = 0;
        if (slen(stem) + slen(tail) > 50) stem[50 - slen(tail)] = 0;
        scpy(out, stem, 64); sapp(out, tail, 64);
        if (dot > 0) sapp(out, base + dot, 64);
        if (!fat_find(dir, out, &t)) return;
    }
}
static void do_new_folder() { prompt = 1; plen = 0; pbuf[0] = 0; }
static void do_rename() { if (sel < 0) { say("Select something first"); return; } prompt = 2; scpy(pbuf, items[ord[sel]].name, 64); plen = slen(pbuf); }
static bool in_trash() { return depth >= 1 && cmp_nocase(stk_n[0], "Trash") == 0; }       // are we looking inside /Trash?
static void do_delete() {
    if (sel < 0 && in_trash() && nitems > 0) { prompt = 4; return; }                      // nothing selected inside the Trash: offer to empty it
    if (sel < 0) { say("Select something first"); return; }
    prompt = 3;
}
static void do_copy(int mode) {
    if (sel < 0) { say("Select something first"); return; }
    clip = items[ord[sel]]; clip_mode = mode;
    say(mode == 1 ? "Copied: choose a folder and press Paste" : "Cut: choose a folder and press Paste");
}
static void do_paste() {
    if (!clip_mode) { say("Nothing to paste"); return; }
    unsigned int dir = cur_dir();
    bool ok;
    if (clip_mode == 2) {
        if (clip.dir == dir) { say("It is already in this folder"); return; }
        ok = fat_move(&clip, dir);
        if (ok) clip_mode = 0;
        after_change(ok ? "Moved" : "Could not move it (is the name already used?)");
    } else {
        char nm[64];
        unique_name(dir, clip.name, nm);
        say("Copying...");
        ok = fat_copy(&clip, dir, nm);
        after_change(ok ? "Copied" : "Could not copy it (disk full or name problem)");
    }
}
static void finish_prompt(bool yes) {
    int p = prompt; prompt = 0;
    if (!yes) { say(""); return; }
    if (p == 1) {
        if (!fat_name_valid(pbuf)) { say("That name is not allowed"); return; }
        unsigned int c;
        bool ok = fat_mkdir(cur_dir(), pbuf, &c);
        after_change(ok ? "Folder created" : "Could not create the folder");
    } else if (p == 2 && sel >= 0) {
        if (!fat_name_valid(pbuf)) { say("That name is not allowed"); return; }
        FatEntry e = items[ord[sel]];
        bool ok = fat_rename(&e, pbuf);
        after_change(ok ? "Renamed" : "Could not rename (name already used?)");
    } else if (p == 3 && sel >= 0) {
        FatEntry e = items[ord[sel]];
        sel = -1;
        if (in_trash()) { bool ok = fat_delete(&e); after_change(ok ? "Deleted for good" : "Could not delete it"); return; }
        // anywhere else: move it into /Trash (made on first use) so it can be put back; a name that is taken there gets " - Copy" added
        FatEntry t; unsigned int tdir; bool ok = true;
        if (fat_resolve("/Trash", &t) && (t.attr & FAT_DIR)) tdir = t.cluster;
        else ok = fat_mkdir(fat_root(), "Trash", &tdir);
        if (ok) {
            char nm[64]; unique_name(tdir, e.name, nm);
            if (cmp_nocase(nm, e.name) != 0) { ok = fat_rename(&e, nm) && fat_find(cur_dir(), nm, &e); }
            if (ok) ok = fat_move(&e, tdir);
        }
        after_change(ok ? "Moved to Trash (open Trash to get it back)" : "Could not move it to the Trash");
    } else if (p == 4) {
        int n = nitems, done = 0;
        for (int i = n - 1; i >= 0; i--) { FatEntry e = items[i]; if (fat_delete(&e)) done++; }
        sel = -1;
        after_change(done == n ? "Trash emptied" : "Trash emptied (some items could not be deleted)");
    }
}

// ---------- drawing ----------
static void draw_folder_icon(int x, int y) {
    gfx_fill(x, y + 2, 7, 3, 0xE8B83A);
    gfx_fill(x, y + 4, 16, 10, 0xF5CB5C);
    gfx_fill(x, y + 4, 16, 2, 0xFFE9A0);
    gfx_rect(x, y + 2, 16, 12, 0xB78A1E);
}
static void draw_file_icon(int x, int y, unsigned int tag) {
    gfx_fill(x + 2, y, 11, 15, 0xFFFFFF);
    gfx_rect(x + 2, y, 11, 15, 0x7F8FA3);
    gfx_fill(x + 9, y, 4, 4, 0xDDE4EE);
    gfx_fill(x + 4, y + 7, 7, 2, tag);
    gfx_fill(x + 4, y + 10, 7, 2, tag);
}
static unsigned int tag_color(const char* n) {
    if (has_ext(n, ".wav") || has_ext(n, ".mp3")) return 0xE07A1F;
    if (has_ext(n, ".xvd")) return 0xD03030;
    if (has_ext(n, ".txt") || has_ext(n, ".md") || has_ext(n, ".c") || has_ext(n, ".cpp") || has_ext(n, ".h")) return 0x4A7FC0;
    if (has_ext(n, ".bmp") || has_ext(n, ".jpg") || has_ext(n, ".jpeg") || has_ext(n, ".png")) return 0x3FA05A;
    return 0x8A96A6;
}
static void clip_text(int x, int y, const char* s, int maxc, unsigned int col) {
    char b[80]; int n = slen(s);
    if (n <= maxc) { gfx_text(x, y, s, col, -1); return; }
    for (int i = 0; i < maxc - 2; i++) b[i] = s[i];
    b[maxc - 2] = '.'; b[maxc - 1] = '.'; b[maxc] = 0;
    gfx_text(x, y, b, col, -1);
}
static void button(int x, int y, int w, int h, const char* label, bool enabled) {
    gfx_gradient_v(x, y, w, h, 0xFDFEFF, 0xDCE6F2);
    gfx_rect(x, y, w, h, 0x8CA2BD);
    gfx_text(x + (w - gfx_text_width(label)) / 2, y + (h - 16) / 2, label, enabled ? 0x14202E : 0x8A94A0, -1);
}
static const char* places_name[7] = { "Computer", "Music", "Videos", "Pictures", "Documents", "Downloads", "Trash" };
static const char* places_path[7] = { "/", "/Music", "/Videos", "/Pictures", "/Documents", "/Downloads", "/Trash" };
static const int tb_x[6] = { 8, 108, 180, 244, 300, 340 };           // toolbar buttons: x of each
static const int tb_w[6] = { 92, 64, 56, 48, 40, 56 };
static const char* tb_label[6] = { "New folder", "Rename", "Delete", "Copy", "Cut", "Paste" };

static void ex_draw(GWin* w, int cx, int cy) {
    (void)w;
    // background
    gfx_fill(cx, cy, CW, CH, 0xFFFFFF);
    if (!fat_ok()) {
        gfx_gradient_v(cx, cy, CW, NAV_H, 0xF4F8FD, 0xDCE6F2);
        gfx_text_bold(cx + 40, cy + 120, "No data drive found", 0x203040, -1);
        gfx_text(cx + 40, cy + 150, "XIE keeps your files on a FAT32 drive (the third drive).", 0x405060, -1);
        gfx_text(cx + 40, cy + 170, "With QEMU add:  -drive format=raw,file=xie-drive.vhd,if=ide,index=2", 0x405060, -1);
        gfx_text(cx + 40, cy + 190, "On a real PC the drive must be a FAT32 disk (set up in a later step).", 0x405060, -1);
        return;
    }
    // navigation bar
    gfx_gradient_v(cx, cy, CW, NAV_H, 0xF4F8FD, 0xDCE6F2);
    button(cx + 8, cy + 5, 40, 26, "Up", depth > 0);
    gfx_fill(cx + 56, cy + 5, CW - 64, 26, 0xFFFFFF);
    gfx_rect(cx + 56, cy + 5, CW - 64, 26, 0x8CA2BD);
    char path[160]; build_path(path, 160);
    clip_text(cx + 64, cy + 10, path, (CW - 80) / 8, 0x14202E);
    // toolbar
    gfx_gradient_v(cx, cy + TOOL_Y, CW, TOOL_H, 0xE7EEF7, 0xD3DFEE);
    gfx_hline(cx, cy + TOOL_Y + TOOL_H - 1, CW, 0xA9BBD2);
    for (int i = 0; i < 6; i++) {
        bool en = true;
        if (i == 1 || i == 2 || i == 3 || i == 4) en = sel >= 0;
        if (i == 5) en = clip_mode != 0;
        const char* lb = tb_label[i];
        if (i == 2 && sel < 0 && in_trash()) { lb = "Empty"; en = nitems > 0; }          // inside the Trash with nothing selected, Delete becomes "Empty"
        button(cx + tb_x[i], cy + TOOL_Y + 3, tb_w[i], 24, lb, en);
    }
    // places pane
    gfx_gradient_v(cx, cy + BODY_Y, PLACES_W, CH - BODY_Y, 0xEAF0F8, 0xD6E1EF);
    gfx_vline(cx + PLACES_W - 1, cy + BODY_Y, CH - BODY_Y, 0xA9BBD2);
    gfx_text_bold(cx + 12, cy + BODY_Y + 8, "Places", 0x1F3A5F, -1);
    for (int i = 0; i < 7; i++) {
        int py = cy + BODY_Y + 32 + i * 26;
        bool here = false;
        if (i == 0) here = depth == 0;
        else if (depth >= 1 && cmp_nocase(stk_n[0], places_name[i]) == 0 && depth == 1) here = true;
        if (here) { gfx_fill(cx + 4, py - 3, PLACES_W - 9, 24, 0xCFE3F7); gfx_rect(cx + 4, py - 3, PLACES_W - 9, 24, 0x7DA2CE); }
        draw_folder_icon(cx + 12, py);
        gfx_text(cx + 34, py, places_name[i], 0x14202E, -1);
    }
    char b1[24], b2[24], line[64];
    if (space_dirty) refresh_space();
    gfx_text(cx + 12, cy + CH - STATUS_H - 52, "Free space", 0x405060, -1);
    kb_str(b1, free_kb); kb_str(b2, total_kb);
    line[0] = 0; sapp(line, b1, 64);
    gfx_text(cx + 12, cy + CH - STATUS_H - 34, line, 0x14202E, -1);
    line[0] = 0; sapp(line, "of ", 64); sapp(line, b2, 64);
    gfx_text(cx + 12, cy + CH - STATUS_H - 18, line, 0x405060, -1);
    // list header
    gfx_gradient_v(cx + LIST_X, cy + BODY_Y, CW - LIST_X, HEAD_H, 0xFAFCFF, 0xE6EDF6);
    gfx_hline(cx + LIST_X, cy + BODY_Y + HEAD_H - 1, CW - LIST_X, 0xBCC9DA);
    gfx_text(cx + LIST_X + 30, cy + BODY_Y + 3, "Name", 0x2A3A4C, -1);
    gfx_text(cx + LIST_X + COL_DATE, cy + BODY_Y + 3, "Date modified", 0x2A3A4C, -1);
    gfx_text(cx + LIST_X + COL_TYPE, cy + BODY_Y + 3, "Type", 0x2A3A4C, -1);
    gfx_text(cx + LIST_X + COL_SIZE, cy + BODY_Y + 3, "Size", 0x2A3A4C, -1);
    // rows
    gfx_clip(cx + LIST_X, cy + LIST_Y, CW - LIST_X, LIST_BOTTOM - LIST_Y);
    for (int r = 0; r < VIS; r++) {
        int i = scroll + r;
        if (i >= nitems) break;
        const FatEntry& e = items[ord[i]];
        int ry = cy + LIST_Y + r * ROW_H;
        bool isdir = (e.attr & FAT_DIR) != 0;
        if (i == sel) { gfx_fill(cx + LIST_X + 2, ry, CW - LIST_X - 20, ROW_H, 0xD3E6FA); gfx_rect(cx + LIST_X + 2, ry, CW - LIST_X - 20, ROW_H, 0x7DA2CE); }
        else if (dragging && drag_row >= 0 && isdir && false) {}
        if (isdir) draw_folder_icon(cx + LIST_X + 8, ry + 3); else draw_file_icon(cx + LIST_X + 8, ry + 3, tag_color(e.name));
        clip_text(cx + LIST_X + 30, ry + 3, e.name, (COL_DATE - 36) / 8, 0x101820);
        char d[16]; fat_date_string(&e, d);
        gfx_text(cx + LIST_X + COL_DATE, ry + 3, d, 0x405060, -1);
        const char* dot = 0;
        for (int k = slen(e.name) - 1; k > 0; k--) if (e.name[k] == '.') { dot = e.name + k + 1; break; }
        char ty[24];
        if (isdir) scpy(ty, "File folder", 24);
        else if (dot && slen(dot) <= 5) { scpy(ty, dot, 8); for (int k = 0; ty[k]; k++) if (ty[k] >= 'a' && ty[k] <= 'z') ty[k] = (char)(ty[k] - 32); sapp(ty, " file", 24); }
        else scpy(ty, "File", 24);
        gfx_text(cx + LIST_X + COL_TYPE, ry + 3, ty, 0x405060, -1);
        if (!isdir) { char sz[24]; size_str(sz, e.size); gfx_text(cx + LIST_X + COL_SIZE, ry + 3, sz, 0x405060, -1); }
    }
    gfx_noclip();
    if (nitems == 0) gfx_text(cx + LIST_X + 40, cy + LIST_Y + 30, "This folder is empty", 0x6A7886, -1);
    // scrollbar
    if (nitems > VIS) {
        int tx = cx + CW - 14, ty0 = cy + LIST_Y, th = LIST_BOTTOM - LIST_Y;
        gfx_fill(tx, ty0, 14, th, 0xEEF2F8);
        int bh = th * VIS / nitems; if (bh < 24) bh = 24;
        int by = ty0 + (th - bh) * scroll / (nitems - VIS);
        gfx_fill(tx + 2, by, 10, bh, 0xB4C6DE); gfx_rect(tx + 2, by, 10, bh, 0x7F9CC0);
    }
    // drag ghost
    if (dragging && drag_row >= 0 && drag_row < nitems) {
        const FatEntry& e = items[ord[drag_row]];
        int gx = cx + drag_x + 10, gy = cy + drag_y + 4;
        gfx_blend(gx - 4, gy - 2, slen(e.name) * 8 + 28, 20, 0x2B5FA8, 170);
        if (e.attr & FAT_DIR) draw_folder_icon(gx, gy); else draw_file_icon(gx, gy, tag_color(e.name));
        gfx_text(gx + 20, gy, e.name, 0xFFFFFF, -1);
    }
    // prompt bar
    if (prompt) {
        int py = cy + LIST_BOTTOM - 34;
        gfx_fill(cx + LIST_X, py, CW - LIST_X, 34, 0xFFF4C6);
        gfx_hline(cx + LIST_X, py, CW - LIST_X, 0xD0B25A);
        if (prompt == 4) {
            gfx_text(cx + LIST_X + 12, py + 9, "Delete everything in the Trash for good?  Y = yes, N = no", 0x3A2A00, -1);
        } else if (prompt == 3) {
            char q[96]; q[0] = 0; sapp(q, in_trash() ? "Delete for good \"" : "Move to Trash \"", 96); sapp(q, items[ord[sel]].name, 96); sapp(q, "\"?  Y = yes, N = no", 96);
            if (items[ord[sel]].attr & FAT_DIR) { q[0] = 0; sapp(q, in_trash() ? "Delete folder and all inside it for good?  Y = yes, N = no" : "Move folder and all inside it to Trash?  Y = yes, N = no", 96); }
            gfx_text(cx + LIST_X + 12, py + 9, q, 0x3A2A00, -1);
        } else {
            gfx_text(cx + LIST_X + 12, py + 9, prompt == 1 ? "New folder name:" : "New name:", 0x3A2A00, -1);
            gfx_fill(cx + LIST_X + 150, py + 5, CW - LIST_X - 270, 24, 0xFFFFFF);
            gfx_rect(cx + LIST_X + 150, py + 5, CW - LIST_X - 270, 24, 0x8C7A3A);
            clip_text(cx + LIST_X + 156, py + 9, pbuf, (CW - LIST_X - 280) / 8, 0x101820);
            if ((ticks / 50) % 2 == 0) gfx_fill(cx + LIST_X + 156 + (plen > (CW - LIST_X - 280) / 8 ? (CW - LIST_X - 280) / 8 : plen) * 8, py + 9, 2, 16, 0x101820);
            gfx_text(cx + CW - 112, py + 9, "Enter / Esc", 0x6A5A20, -1);
        }
    }
    // status bar
    gfx_gradient_v(cx, cy + CH - STATUS_H, CW, STATUS_H, 0xEEF3FA, 0xD9E3F0);
    gfx_hline(cx, cy + CH - STATUS_H, CW, 0xA9BBD2);
    char st[96];
    if (msg[0]) scpy(st, msg, 96);
    else if (sel >= 0 && sel < nitems) {
        const FatEntry& e = items[ord[sel]];
        st[0] = 0; sapp(st, e.name, 40); sapp(st, e.attr & FAT_DIR ? "  -  File folder" : "  -  ", 96);
        if (!(e.attr & FAT_DIR)) { char sz[24]; size_str(sz, e.size); sapp(st, sz, 96); }
    } else { int n = num_str(st, (unsigned)nitems); scpy(st + n, nitems == 1 ? " item" : " items", 8); }
    gfx_text(cx + 10, cy + CH - STATUS_H + 4, st, 0x203040, -1);
}

// ---------- input ----------
static int row_at(int x, int y) {                                   // list row under a point (client coords), or -1
    if (x < LIST_X || x >= CW - 14 || y < LIST_Y || y >= LIST_BOTTOM) return -1;
    int i = scroll + (y - LIST_Y) / ROW_H;
    return i < nitems ? i : -1;
}
static int place_at(int x, int y) {
    if (x >= PLACES_W || y < BODY_Y + 29) return -1;
    int i = (y - (BODY_Y + 29)) / 26;
    return (i >= 0 && i < 7) ? i : -1;
}

static bool ex_click(GWin* w, int x, int y) {
    (void)w;
    msg[0] = 0;
    if (!fat_ok()) return true;
    if (prompt) return true;
    if (y < NAV_H) { if (x >= 8 && x < 48 && y >= 5 && y < 31) go_up(); return true; }
    if (y < BODY_Y) {
        for (int i = 0; i < 6; i++) if (x >= tb_x[i] && x < tb_x[i] + tb_w[i] && y >= TOOL_Y + 3 && y < TOOL_Y + 27) {
            if (i == 0) do_new_folder(); else if (i == 1) do_rename(); else if (i == 2) do_delete();
            else if (i == 3) do_copy(1); else if (i == 4) do_copy(2); else do_paste();
        }
        return true;
    }
    int p = place_at(x, y);
    if (p >= 0) { if (!go_path(places_path[p])) say("That folder does not exist on this drive yet"); return true; }
    if (x >= CW - 14 && y >= LIST_Y && y < LIST_BOTTOM && nitems > VIS) {          // scrollbar track: page up / down
        int by = LIST_Y + (LIST_BOTTOM - LIST_Y) * 0 ;
        (void)by;
        if (y < LIST_Y + (LIST_BOTTOM - LIST_Y) * scroll / nitems) scroll -= VIS; else scroll += VIS;
        if (scroll < 0) scroll = 0;
        if (scroll > nitems - VIS) scroll = nitems - VIS;
        return true;
    }
    int r = row_at(x, y);
    if (r < 0) { sel = -1; return true; }
    unsigned int now = ticks;
    bool dbl = (r == last_click_row && now - last_click_tick < 60);
    last_click_row = r; last_click_tick = now;
    sel = r;
    if (dbl) { FatEntry e = items[ord[r]]; last_click_row = -2; open_entry(e); return true; }
    drag_row = r; drag_x = x; drag_y = y; dragging = false;
    return true;
}
static bool ex_move(GWin* w, int x, int y, bool left_down) {
    (void)w;
    if (!left_down || drag_row < 0) return false;
    int dx = x - drag_x, dy = y - drag_y;
    if (!dragging && (dx * dx + dy * dy) > 64) dragging = true;
    if (dragging) { drag_x = x; drag_y = y; return true; }
    return false;
}
static bool ex_release(GWin* w, int x, int y) {
    (void)w;
    bool was = dragging;
    int from = drag_row;
    drag_row = -1; dragging = false;
    if (!was || from < 0 || from >= nitems) return was;
    FatEntry src = items[ord[from]];
    unsigned int target = 0; bool have = false;
    int r = row_at(x, y);
    if (r >= 0 && r != from && (items[ord[r]].attr & FAT_DIR)) { target = items[ord[r]].cluster; have = true; }
    int p = place_at(x, y);
    if (p >= 0) {
        FatEntry t;
        if (fat_resolve(places_path[p], &t) && (t.attr & FAT_DIR)) { target = (p == 0) ? fat_root() : t.cluster; have = true; }
    }
    if (y < NAV_H && x >= 56) { if (depth > 0) { target = depth >= 2 ? stk_c[depth - 2] : fat_root(); have = true; } }
    if (!have) return true;
    if (target == src.dir || ((src.attr & FAT_DIR) && target == src.cluster)) { say("Choose a different folder"); return true; }
    bool ok = fat_move(&src, target);
    after_change(ok ? "Moved" : "Could not move it (is the name already used?)");
    return true;
}
static bool ex_key(GWin* w, int key) {
    (void)w;
    if (!fat_ok()) return false;
    msg[0] = 0;
    if (prompt == 3 || prompt == 4) {
        if (key == 'y' || key == 'Y' || key == 13 || key == '\n') finish_prompt(true);
        else if (key == 'n' || key == 'N' || key == 27) finish_prompt(false);
        return true;
    }
    if (prompt) {
        if (key == 27) { finish_prompt(false); return true; }
        if (key == 13 || key == '\n') { finish_prompt(true); return true; }
        if (key == 8) { if (plen > 0) pbuf[--plen] = 0; return true; }
        if (key >= 32 && key < 127 && plen < 60) { pbuf[plen++] = (char)key; pbuf[plen] = 0; }
        return true;
    }
    if (key == 1) { if (sel > 0) sel--; else if (sel < 0 && nitems) sel = 0; show_sel(); return true; }
    if (key == 2) { if (sel < nitems - 1) sel++; show_sel(); return true; }
    if (key == 17) { sel = sel - VIS < 0 ? 0 : sel - VIS; if (nitems == 0) sel = -1; show_sel(); return true; }
    if (key == 18) { sel = sel + VIS >= nitems ? nitems - 1 : sel + VIS; show_sel(); return true; }
    if (key == 14) { sel = nitems ? 0 : -1; show_sel(); return true; }
    if (key == 15) { sel = nitems - 1; show_sel(); return true; }
    if (key == 8 || key == 3) { go_up(); return true; }
    if ((key == 13 || key == '\n' || key == 4) && sel >= 0) { FatEntry e = items[ord[sel]]; open_entry(e); return true; }
    if (key == 16) { do_delete(); return true; }
    if (key == 'n' || key == 'N') { do_new_folder(); return true; }
    if (key == 'r' || key == 'R') { do_rename(); return true; }
    if (key == 'c' || key == 'C') { do_copy(1); return true; }
    if (key == 'x' || key == 'X') { do_copy(2); return true; }
    if (key == 'v' || key == 'V') { do_paste(); return true; }
    return true;
}
static void ex_init(GWin* w) {
    (void)w;
    msg[0] = 0; prompt = 0; sel = -1; scroll = 0; depth = 0; drag_row = -1; dragging = false; last_click_row = -2;
    if (!fat_ok()) fat_mount();
    if (fat_ok()) { reload(); refresh_space(); }
}

static void ex_resize(GWin*, int cw, int ch) { CW = cw; CH = ch; if (scroll > 0 && scroll + VIS > nitems) { scroll = nitems - VIS; if (scroll < 0) scroll = 0; } }
const GApp gapp_explorer = {
    "Files", icon16_files, 780, 500, ex_init, ex_draw, ex_click, ex_move, ex_release, ex_key, 0, 0, ex_resize
};
