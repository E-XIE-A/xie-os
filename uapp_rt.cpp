// uapp_rt.cpp - the runtime of a ring 3 app: entry point, system calls, draw command writers. See uapp_rt.h and ua.h.
#include "uapp_rt.h"

extern "C" {
void* memcpy(void* d, const void* s, unsigned n) { void* r = d; asm volatile ("rep movsb" : "+D"(d), "+S"(s), "+c"(n) : : "memory"); return r; }
void* memmove(void* d, const void* s, unsigned n) {
    unsigned char* a = (unsigned char*)d; const unsigned char* b = (const unsigned char*)s;
    if (a < b) { while (n--) *a++ = *b++; } else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
void* memset(void* d, int c, unsigned n) { void* r = d; asm volatile ("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory"); return r; }
void __stack_chk_fail() { asm volatile ("int $0x80" : : "a"(99), "b"(0)); for (;;) {} }    // 99 is not a allowed call: the kernel stops the app
}

static inline int sys(int num) { int r; asm volatile ("int $0x80" : "=a"(r) : "a"(num), "b"(0) : "memory"); return r; }
static unsigned int pool_used = 0;
volatile unsigned int ticks = 0;                       // the kernel timer (centiseconds), updated before every event: ported apps read it for random numbers

static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }
static void scpy(char* d, const char* s, int max) { int i = 0; for (; i < max - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }

// ---- draw commands ----
void ua_begin_draw() { UA_MAILBOX->ncmd = 0; pool_used = 0; }
static bool room(unsigned int k) { return UA_MAILBOX->ncmd + k <= UA_NCMD; }
static void put(int v) { UA_MAILBOX->cmds[UA_MAILBOX->ncmd++] = v; }
void gfx_fill(int x, int y, int w, int h, unsigned int c) { if (!room(6)) return; put(UAC_FILL); put(x); put(y); put(w); put(h); put((int)c); }
void gfx_rect(int x, int y, int w, int h, unsigned int c) { if (!room(6)) return; put(UAC_RECT); put(x); put(y); put(w); put(h); put((int)c); }
void gfx_hline(int x, int y, int w, unsigned int c) { if (!room(5)) return; put(UAC_HLINE); put(x); put(y); put(w); put((int)c); }
void gfx_gradient_v(int x, int y, int w, int h, unsigned int c0, unsigned int c1) { if (!room(7)) return; put(UAC_GRAD_V); put(x); put(y); put(w); put(h); put((int)c0); put((int)c1); }
void gfx_char(int x, int y, unsigned char ch, unsigned int fg, long bg) { if (!room(6)) return; put(UAC_CHAR); put(x); put(y); put(ch); put((int)fg); put((int)bg); }
void gfx_text(int x, int y, const char* s, unsigned int fg, long bg) {
    int n = slen(s); if (n > 199) n = 199;
    if (!room(6) || pool_used + (unsigned)n + 1 > UA_POOL) return;
    unsigned int off = pool_used;
    for (int i = 0; i < n; i++) UA_MAILBOX->pool[off + i] = s[i];
    UA_MAILBOX->pool[off + n] = 0; pool_used += (unsigned)n + 1;
    put(UAC_TEXT); put(x); put(y); put((int)fg); put((int)bg); put((int)off);
}
void gfx_clip(int x, int y, int w, int h) { if (!room(5)) return; put(UAC_CLIP); put(x); put(y); put(w); put(h); }
void gfx_noclip() { if (!room(1)) return; put(UAC_NOCLIP); }
void gfx_pixel(int x, int y, unsigned int c) { if (!room(4)) return; put(UAC_PIXEL); put(x); put(y); put((int)c); }
void gfx_vline(int x, int y, int h, unsigned int c) { if (!room(5)) return; put(UAC_VLINE); put(x); put(y); put(h); put((int)c); }
void gfx_bevel(int x, int y, int w, int h, int style) { if (!room(6)) return; put(UAC_BEVEL); put(x); put(y); put(w); put(h); put(style); }
void gfx_gradient_h(int x, int y, int w, int h, unsigned int c0, unsigned int c1) { if (!room(7)) return; put(UAC_GRAD_H); put(x); put(y); put(w); put(h); put((int)c0); put((int)c1); }
void gfx_blend(int x, int y, int w, int h, unsigned int c, int a) { if (!room(7)) return; put(UAC_BLEND); put(x); put(y); put(w); put(h); put((int)c); put(a); }
void gfx_blend_gv(int x, int y, int w, int h, unsigned int c0, unsigned int c1, int a0, int a1, int tr, int br) { if (!room(11)) return; put(UAC_BLEND_GV); put(x); put(y); put(w); put(h); put((int)c0); put((int)c1); put(a0); put(a1); put(tr); put(br); }
void gfx_sprite_scaled(int x, int y, const unsigned char* px, int w, int h, int sc) { if (!room(7)) return; put(UAC_SPRITE); put(x); put(y); put((__INTPTR_TYPE__)px); put(w); put(h); put(sc); }
void gfx_sprite(int x, int y, const unsigned char* px, int w, int h) { gfx_sprite_scaled(x, y, px, w, h, 1); }
void gfx_icon(int x, int y, const unsigned int* pal, const unsigned char* px, int w, int h) { if (!room(7)) return; put(UAC_ICON); put(x); put(y); put((__INTPTR_TYPE__)pal); put((__INTPTR_TYPE__)px); put(w); put(h); }
void gfx_blit_scaled(int dx, int dy, int dw, int dh, const unsigned int* src, int sw, int sh, int st) { if (!room(9)) return; put(UAC_BLIT); put(dx); put(dy); put(dw); put(dh); put((__INTPTR_TYPE__)src); put(sw); put(sh); put(st); }
void gfx_char_scaled(int x, int y, unsigned char ch, unsigned int fg, int s) { if (!room(6)) return; put(UAC_CHAR_SCALED); put(x); put(y); put(ch); put((int)fg); put(s); }
unsigned int gfx_mix(unsigned int a, unsigned int b, int t) {
    if (t < 0) t = 0;
    if (t > 256) t = 256;
    unsigned int r = 0;
    for (int s = 0; s <= 16; s += 8) { int ca = (a >> s) & 255, cb = (b >> s) & 255; r |= (unsigned int)((ca * (256 - t) + cb * t) >> 8) << s; }
    return r;
}
void gfx_text_bold(int x, int y, const char* s, unsigned int fg, long bg) {
    int n = slen(s); if (n > 199) n = 199;
    if (!room(6) || pool_used + (unsigned)n + 1 > UA_POOL) return;
    unsigned int off = pool_used;
    for (int i = 0; i < n; i++) UA_MAILBOX->pool[off + i] = s[i];
    UA_MAILBOX->pool[off + n] = 0; pool_used += (unsigned)n + 1;
    put(UAC_TEXT_BOLD); put(x); put(y); put((int)fg); put((int)bg); put((int)off);
}
int gfx_text_width(const char* s) { scpy(UA_MAILBOX->text, s, 256); return sys(UAS_TEXT_WIDTH); }

void shell_datetime(int* y, int* mo, int* d, int* h24, int* mi, int* sec) {          // the Clock app: the kernel reads the clock chip
    UA_MAILBOX->a0 = 0; int a = sys(UAS_DATETIME); UA_MAILBOX->a0 = 1; int b = sys(UAS_DATETIME);
    *y = a / 512; *mo = (a / 32) & 15; *d = a & 31; *h24 = b / 4096; *mi = (b / 64) & 63; *sec = b & 63;
}

// ---- more file calls ----
bool u_wbegin(const char* path) { scpy(UA_MAILBOX->path, path, 256); return sys(UAS_WRITE_BEGIN) == 0; }
bool u_wdata(const void* d, unsigned int n) { UA_MAILBOX->a0 = (__INTPTR_TYPE__)d; UA_MAILBOX->a1 = (__INTPTR_TYPE__)n; return sys(UAS_WRITE_DATA) == 0; }
bool u_wpatch(const void* d512) { UA_MAILBOX->a0 = (__INTPTR_TYPE__)d512; return sys(UAS_WRITE_PATCH) == 0; }
void u_fast(bool on) { UA_MAILBOX->fast = on ? 1 : 0; }
bool u_wend() { return sys(UAS_WRITE_END) == 0; }
void gwin_damage_all() {}
void gwin_damage_rect(int, int, int, int) {}          // the window always redraws everything after an event
int u_file_list(const char* path, UaDirEnt* out, int n, int skip) { scpy(UA_MAILBOX->path, path, 256); UA_MAILBOX->a0 = (__INTPTR_TYPE__)out; UA_MAILBOX->a1 = n; UA_MAILBOX->a2 = skip; return sys(UAS_FILE_LIST); }
int u_file_read_at(const char* path, void* dst, int room_, int off) { scpy(UA_MAILBOX->path, path, 256); UA_MAILBOX->a0 = (__INTPTR_TYPE__)dst; UA_MAILBOX->a1 = room_; UA_MAILBOX->a2 = off; return sys(UAS_FILE_READ_AT); }
bool u_mkdir(const char* path) { scpy(UA_MAILBOX->path, path, 256); return sys(UAS_FILE_MKDIR) == 0; }
bool u_delete(const char* path) { scpy(UA_MAILBOX->path, path, 256); return sys(UAS_FILE_DELETE) == 0; }
bool u_rename(const char* path, const char* nn) { scpy(UA_MAILBOX->path, path, 256); scpy(UA_MAILBOX->text, nn, 256); return sys(UAS_FILE_RENAME) == 0; }
bool u_move(const char* path, const char* into) { scpy(UA_MAILBOX->path, path, 256); scpy(UA_MAILBOX->text, into, 256); return sys(UAS_FILE_MOVE) == 0; }
bool u_copy(const char* path, const char* to) { scpy(UA_MAILBOX->path, path, 256); scpy(UA_MAILBOX->text, to, 256); return sys(UAS_FILE_COPY) == 0; }
int u_drive_info(int what) { UA_MAILBOX->a0 = what; return sys(UAS_DRIVE_INFO); }
const char* u_drive_label() { static char l[64]; UA_MAILBOX->a0 = 2; int n = sys(UAS_DRIVE_INFO); if (n < 0 || n > 63) n = 0; for (int i = 0; i < n; i++) l[i] = UA_MAILBOX->text[i]; l[n] = 0; return l; }
bool u_wallpaper(const unsigned int* px, int w, int h, int st, const char* path) { scpy(UA_MAILBOX->path, path, 256); UA_MAILBOX->a0 = (__INTPTR_TYPE__)px; UA_MAILBOX->a1 = w; UA_MAILBOX->a2 = h; UA_MAILBOX->a3 = st; return sys(UAS_WALLPAPER) == 0; }

// ---- "open this file in another app" (the Files app): request_file() remembers the file, gwin_open() asks the kernel to open that app ----
static char open_path[200];
__attribute__((weak)) void notepad_request_file(const char* p) { scpy(open_path, p, 200); }
__attribute__((weak)) void code_request_file(const char* p) { scpy(open_path, p, 200); }
__attribute__((weak)) void media_request_file(const char* name) { scpy(open_path, name, 200); }
__attribute__((weak)) void pictures_request_file(unsigned int, const char* name, const char* dirpath) {
    int n = 0; for (; dirpath[n] && n < 150; n++) open_path[n] = dirpath[n];
    if (n == 0 || open_path[n - 1] != '/') open_path[n++] = '/';
    for (int i = 0; name[i] && n < 199; i++) open_path[n++] = name[i];
    open_path[n] = 0;
}
void gwin_open(int app) { scpy(UA_MAILBOX->path, open_path, 256); UA_MAILBOX->a0 = app; sys(UAS_OPEN_APP); }

// ---- keyboard modifiers and a small heap (first fit, inside the box's data area; the kernel tells us where it is) ----
bool shift_held = false, ctrl_held = false;
struct HB { unsigned int size, used; };
static bool heap_up = false;
static unsigned int hlo = 0, hhi = 0;
static void heap_init() { hlo = (UA_MAILBOX->heap_lo + 15) & ~15u; hhi = UA_MAILBOX->heap_hi & ~15u; HB* b = (HB*)hlo; b->size = hhi - hlo - 8; b->used = 0; heap_up = true; }
void* kmalloc(unsigned int n) {
    if (!heap_up) heap_init();
    n = (n + 15) & ~15u; if (n == 0) n = 16;
    for (HB* b = (HB*)hlo; (__UINTPTR_TYPE__)b + 8 <= hhi; b = (HB*)((char*)b + 8 + b->size)) {
        if (b->used || b->size < n) continue;
        if (b->size >= n + 8 + 16) { HB* r = (HB*)((char*)b + 8 + n); r->size = b->size - n - 8; r->used = 0; b->size = n; }
        b->used = 1;
        return (char*)b + 8;
    }
    return 0;
}
void kfree(void* p) {
    if (!p || !heap_up || (__UINTPTR_TYPE__)p < hlo + 8 || (__UINTPTR_TYPE__)p >= hhi) return;
    ((HB*)((char*)p - 8))->used = 0;
    for (HB* b = (HB*)hlo; (__UINTPTR_TYPE__)b + 8 <= hhi; ) {               // join neighbouring free blocks
        HB* nx = (HB*)((char*)b + 8 + b->size);
        if (!b->used && (__UINTPTR_TYPE__)nx + 8 <= hhi && !nx->used) b->size += 8 + nx->size;
        else b = nx;
    }
}

// ---- files ----
void u_clip_set(const char* s, int n) { UA_MAILBOX->a0 = (__INTPTR_TYPE__)s; UA_MAILBOX->a1 = n; sys(UAS_CLIP_SET); }
int u_clip_get(char* d, int room_) { UA_MAILBOX->a0 = (__INTPTR_TYPE__)d; UA_MAILBOX->a1 = room_; return sys(UAS_CLIP_GET); }
bool u_drive_ok() { return sys(UAS_DRIVE_OK) == 1; }
int u_file_size(const char* path) { scpy(UA_MAILBOX->path, path, 256); return sys(UAS_FILE_STAT); }
int u_file_read(const char* path, void* dst, int room_) { scpy(UA_MAILBOX->path, path, 256); UA_MAILBOX->a0 = (__INTPTR_TYPE__)dst; UA_MAILBOX->a1 = room_; return sys(UAS_FILE_READ); }
bool u_file_write(const char* path, const void* src, int len) { scpy(UA_MAILBOX->path, path, 256); UA_MAILBOX->a0 = (__INTPTR_TYPE__)src; UA_MAILBOX->a1 = len; return sys(UAS_FILE_WRITE) == 0; }

// ---- the entry point: the kernel starts the app here for every event, the variables keep their values between events ----
extern "C" void ua_main() {
    UaMail* m = UA_MAILBOX;
    if (m->magic != UA_MAGIC) return;
    ticks = m->ticks;
    shift_held = (m->a3 & 1) != 0; ctrl_held = (m->a3 & 2) != 0;
    if (m->cmd == UA_DRAW) ua_begin_draw();
    m->ret = ua_event(m->cmd);
}

// ---- the media disk and the sound card (their driver stays in the kernel; the app asks through checked calls, see ua.h) ----
#include "gfx_audio.h"
static int audio_op(int op, int a = 0) { UA_MAILBOX->a0 = op; UA_MAILBOX->a1 = a; return sys(UAS_AUDIO); }
static int media_op(int op, int i = 0, void* dst = 0) { UA_MAILBOX->a0 = op; UA_MAILBOX->a1 = i; UA_MAILBOX->a2 = (__INTPTR_TYPE__)dst; return sys(UAS_MEDIA_INFO); }
static MediaEntry g_ents[MEDIA_MAX]; static bool g_ent_ok[MEDIA_MAX]; static char g_fnames[MEDIA_MAX][64]; static bool g_fn_ok[MEDIA_MAX]; static char g_pl[4][64];
bool media_init() { for (int i = 0; i < MEDIA_MAX; i++) { g_ent_ok[i] = false; g_fn_ok[i] = false; } return media_op(UAM_INIT) == 1; }
int media_count() { int n = media_op(UAM_COUNT); return n < 0 ? 0 : (n > MEDIA_MAX ? MEDIA_MAX : n); }
const MediaEntry* media_entry(int i) {
    if (i < 0 || i >= MEDIA_MAX) return 0;
    if (!g_ent_ok[i]) { if (media_op(UAM_ENTRY, i, &g_ents[i]) != 0) return 0; g_ent_ok[i] = true; }
    return &g_ents[i];
}
const char* media_name(int i) { const MediaEntry* e = media_entry(i); return e ? e->title : ""; }
const char* media_file(int i) {
    if (i < 0 || i >= MEDIA_MAX) return "";
    if (!g_fn_ok[i]) { if (media_op(UAM_FILE, i) != 0) return ""; scpy(g_fnames[i], UA_MAILBOX->text, 64); g_fn_ok[i] = true; }
    return g_fnames[i];
}
int media_playlist_count() { int n = media_op(UAM_PL_COUNT); return n < 0 ? 0 : (n > 4 ? 4 : n); }
const char* media_playlist_name(int i) { if (i < 0 || i > 3 || media_op(UAM_PL_NAME, i) != 0) return ""; scpy(g_pl[i], UA_MAILBOX->text, 64); return g_pl[i]; }
bool media_read(int track, unsigned int offset, unsigned char* dst, unsigned int n) { UA_MAILBOX->a0 = (__INTPTR_TYPE__)dst; UA_MAILBOX->a1 = (__INTPTR_TYPE__)n; UA_MAILBOX->a2 = (__INTPTR_TYPE__)offset; UA_MAILBOX->a3 = track; return sys(UAS_MEDIA_READ) == 1; }
int  audio_play(int track) { return audio_op(UAA_PLAY, track); }
void audio_seek(unsigned seconds) { audio_op(UAA_SEEK, (int)seconds); }
unsigned audio_millis() { return (unsigned)audio_op(UAA_MILLIS); }
void audio_levels(unsigned char* out) { audio_op(UAA_LEVELS, (__INTPTR_TYPE__)out); }
void audio_pause(bool on) { audio_op(UAA_PAUSE, on ? 1 : 0); }
void audio_stop() { audio_op(UAA_STOP); }
bool audio_playing() { return audio_op(UAA_PLAYING) == 1; }
bool audio_paused() { return audio_op(UAA_PAUSED) == 1; }
int  audio_track() { return audio_op(UAA_TRACK); }
unsigned audio_seconds() { return (unsigned)audio_op(UAA_SECONDS); }
unsigned audio_total_seconds() { return (unsigned)audio_op(UAA_TOTAL); }
void audio_set_volume(int v) { audio_op(UAA_SETVOL, v); }
int  audio_volume() { return audio_op(UAA_VOL); }
bool audio_card_found() { return audio_op(UAA_CARD) == 1; }
// sound the app makes itself (Video Editor): handed to the kernel in pieces, the sound card pulls them out
void u_feed_reset(unsigned start) { audio_op(UAA_FEED_RESET, (int)start); }
int  u_feed_push(const void* d, unsigned n) { UA_MAILBOX->a2 = (__INTPTR_TYPE__)n; return audio_op(UAA_FEED_PUSH, (__INTPTR_TYPE__)d); }
int  u_feed_begin(unsigned rate, unsigned chans, unsigned total) { UA_MAILBOX->a2 = (int)chans; UA_MAILBOX->a3 = (int)total; return audio_op(UAA_FEED_BEGIN, (int)rate); }
unsigned u_feed_end() { return (unsigned)audio_op(UAA_FEED_END); }
unsigned u_feed_req() { return (unsigned)audio_op(UAA_FEED_REQ); }

// ---- the small system apps: machine state and settings (all checked by the kernel, see UAS_SYS in ua.h) ----
static UaSys g_us; static UaSysWin g_uw;
const UaSys* u_sys() { UA_MAILBOX->a0 = UASY_GET; UA_MAILBOX->a1 = (__INTPTR_TYPE__)&g_us; sys(UAS_SYS); return &g_us; }
int u_win_count() { UA_MAILBOX->a0 = UASY_WIN_COUNT; return sys(UAS_SYS); }
const UaSysWin* u_win_at(int i) { UA_MAILBOX->a0 = UASY_WIN_AT; UA_MAILBOX->a1 = i; UA_MAILBOX->a2 = (__INTPTR_TYPE__)&g_uw; return sys(UAS_SYS) == 0 ? &g_uw : 0; }
void u_win_close(int app) { UA_MAILBOX->a0 = UASY_WIN_CLOSE; UA_MAILBOX->a1 = app; sys(UAS_SYS); }
void u_set_volume(int v) { UA_MAILBOX->a0 = UASY_SET_VOL; UA_MAILBOX->a1 = v; sys(UAS_SYS); }
void u_set_look(int dark) { UA_MAILBOX->a0 = UASY_SET_LOOK; UA_MAILBOX->a1 = dark; sys(UAS_SYS); }
void u_set_tz(int minutes_east, int dst) { UA_MAILBOX->a0 = UASY_SET_TZ; UA_MAILBOX->a1 = minutes_east; UA_MAILBOX->a2 = dst; sys(UAS_SYS); }
void u_set_mouse(int v) { UA_MAILBOX->a0 = UASY_SET_MOUSE; UA_MAILBOX->a1 = v; sys(UAS_SYS); }
void u_set_wallpaper(int p) { UA_MAILBOX->a0 = UASY_SET_WALL; UA_MAILBOX->a1 = p; sys(UAS_SYS); }
bool u_set_time(int y, int mo, int d, int h, int mi) { static int t[5]; t[0] = y; t[1] = mo; t[2] = d; t[3] = h; t[4] = mi; UA_MAILBOX->a0 = UASY_SET_TIME; UA_MAILBOX->a1 = (__INTPTR_TYPE__)t; return sys(UAS_SYS) == 0; }
void u_beep(int hz, int cs) { UA_MAILBOX->a0 = UASY_BEEP; UA_MAILBOX->a1 = hz; UA_MAILBOX->a2 = cs; sys(UAS_SYS); }
void u_win_min(int app) { UA_MAILBOX->a0 = UASY_WIN_MIN; UA_MAILBOX->a1 = app; sys(UAS_SYS); }
bool u_set_aname(const char* n) { int i = 0; for (; i < 15 && n[i]; i++) UA_MAILBOX->text[i] = n[i]; UA_MAILBOX->text[i] = 0; UA_MAILBOX->a0 = UASY_SET_ANAME; return sys(UAS_SYS) == 0; }
void u_win_open(int app) { UA_MAILBOX->a0 = UASY_WIN_OPEN; UA_MAILBOX->a1 = app; sys(UAS_SYS); }
