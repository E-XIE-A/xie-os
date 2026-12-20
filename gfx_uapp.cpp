// gfx_uapp.cpp - the kernel side of the ring 3 app box. Read ua.h first.
//
// The kernel treats everything the app writes as hostile: draw commands are range-checked and clipped to the app's own window, texts are
// cut to length, file names are checked (no "..", nothing under /System), buffer addresses must lie inside the box, and sizes are limited.
// An app that breaks a rule, crashes, or runs for more than 3 seconds in one call is stopped by the CPU or the watchdog.
#include "ua.h"
#include "gfx.h"
#include "gfx_fat.h"
#include "gfx_audio.h"
#include "gfx_uapp.h"
#include "gfx_cfg.h"
#include "gfx_win.h"
#include "gfx_vista.h"
#include "gfx_assist.h"
#include "gfx_net.h"
#include "ua_layout.h"
int net_io_send(int h, const void* d, int n); int net_io_recv(int h, void* b, int n);       // gfx_net.cpp
extern "C" const unsigned char _binary_tls_app_bin_start[]; extern "C" const unsigned char _binary_tls_app_bin_end[];
void code_request_file(const char* p);
struct SysBlock { unsigned int size; unsigned int free; SysBlock* next; unsigned int magic; };   // same as kernel.cpp
struct SysFile { char name[16]; char* data; unsigned int size; bool used; };
extern SysBlock* heap_first; extern SysFile files[16]; extern char os_name[16]; extern bool disk_present, mouse_present; extern int pointer_speed;
void apply_pointer_speed(); void beep(unsigned int frequency, unsigned int hundredths);
void shell_set_datetime(int y, int mo, int d, int h24, int mi);
void shell_set_timezone(int minutes_east, int dst);                         // gfx_shell.cpp
void shell_datetime_utc(int* y, int* mo, int* d, int* h24, int* mi, int* s);   // gfx_shell.cpp: the PC's clock, UTC

extern "C" int enter_user(unsigned int entry, unsigned int user_esp, unsigned int page_dir);
extern "C" void leave_user(int code);
extern "C" void crypto_random(void* buf, unsigned int n);
void shell_datetime(int* y, int* mo, int* d, int* h24, int* mi, int* s);   // gfx_shell.cpp
extern "C" unsigned int g_cr3_slot[UA_SLOTS];
extern "C" void uapp_map_text(int k, unsigned int text_end, int span);
extern "C" unsigned int g_pae_on;
extern volatile unsigned int ticks;
extern volatile bool g_sbx_active;                       // gfx_sandbox.cpp: shared with the renderer: "some ring 3 box is running" (fault + watchdog hooks)
extern volatile unsigned int g_sbx_cpu, g_sbx_cpu_limit;
volatile bool g_uapp_running = false;                    // true while an app (not the renderer) is running

// Several boxes: box k (0..UA_SLOTS-1) is real memory at UA_SLOT_PHYS(k); the app inside always sees it at UA_BASE. The kernel works on box g_cur.
static int g_cur = 0;
static int g_audio_owner = -1;
// sound that an app makes itself (Video Editor preview) goes through this window: the app pushes chunks, the sound card's pump pulls them out
static unsigned char g_feed[0x40000]; static unsigned g_feed_off = 0, g_feed_len = 0, g_feed_rs = 0, g_feed_re = 0;
static void feed_cb(unsigned off, unsigned char* dst, unsigned n) {
    g_feed_rs = off; g_feed_re = off + n;
    for (unsigned i = 0; i < n; i++) { unsigned p = off + i; dst[i] = (p >= g_feed_off && p - g_feed_off < g_feed_len) ? g_feed[p - g_feed_off] : 0; }     // missing sound = silence
}                  // the box that started the sound now playing (its sound stops with it)
static int g_net_h = -1; static unsigned int g_net_deadline = 0;                  // the ONE connection the secure-connection box may use, and the time it has to finish
struct SysOp { int op, app; }; static SysOp g_sysq[4]; static int g_sysq_n = 0;       // window opens / closes asked for by an app: done by uapp_sys_pump() from the desktop loop, never inside the app's own event
void uapp_sys_pump() {
    while (g_sysq_n > 0) {
        SysOp o = g_sysq[0]; for (int i = 1; i < g_sysq_n; i++) g_sysq[i - 1] = g_sysq[i]; g_sysq_n--;
        if (o.op == UASY_WIN_OPEN) gwin_open(o.app); else if (o.op == UASY_WIN_CLOSE) gwin_close(o.app);
        else if (o.op == UASY_WIN_MIN) {                                          // gwin_focus() on the front window minimises it; on another window it brings it forward
            for (int i = 0; i < gwin_count(); i++) if (gwin_app_at(i) == o.app) { if (!gwin_is_front(i)) gwin_focus(i); if (gwin_is_front(i)) gwin_focus(i); break; }
        }
    }
}
static int g_open_app = -1; static char g_open_path[200];     // "open this file in another app": done after the asking app's event has ended (an app box can not be started from inside another one)
static bool g_alive[UA_SLOTS], g_used[UA_SLOTS], g_dummy_[1];
static unsigned char g_span[UA_SLOTS];   // how many boxes in a row the app has: 1 (4 MB), 2 (8 MB, Pictures) or 4 (16 MB, Photo Lab)
static FatWriter g_wr[UA_SLOTS]; static bool g_wr_on[UA_SLOTS], g_wr_done[UA_SLOTS];   // a file the app is writing piece by piece (one per box)
static void audio_release(int k) { if (g_audio_owner == k) { audio_stop(); g_audio_owner = -1; } }
static void close_writer(int k) { if (g_wr_on[k]) { fat_wclose(&g_wr[k]); g_wr_on[k] = false; } g_wr_done[k] = false; }
static inline unsigned int span_of(int k) { return g_span[k] ? g_span[k] : 1u; }
extern bool shift_held, ctrl_held;                     // kernel.cpp: keyboard modifiers, passed to the app with every event
static signed char g_ram_state[UA_SLOTS];              // 0 not checked, 1 ok, -1 not there
static char g_why[UA_SLOTS][64];
static inline unsigned int phys(unsigned int v) { return UA_SLOT_PHYS(g_cur) + (v - UA_BASE); }   // an address inside the app's box -> where it really is
#define MAIL ((UaMail*)phys(UA_MAIL))

static void kzero(void* d, unsigned int n) { asm volatile ("rep stosb" : "+D"(d), "+c"(n) : "a"(0) : "memory"); }
static void kcopy(void* d, const void* s, unsigned int n) { unsigned char* a = (unsigned char*)d; const unsigned char* b = (const unsigned char*)s; while (n--) *a++ = *b++; }
static void scopy_n(char* d, const char* s, unsigned int max) { unsigned int i = 0; for (; i + 1 < max && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// ---- called when the app misbehaves (from the fault handler, the watchdog or a forbidden system call) ----
extern "C" void uapp_crash(const char* why, unsigned int eip, unsigned int addr) {
    (void)eip; (void)addr;
    scopy_n(g_why[g_cur], why, sizeof(g_why[0]));
    audio_release(g_cur);
    g_alive[g_cur] = false;
    g_uapp_running = false;
    g_sbx_active = false;
    leave_user(-1);                                       // returns -1 from enter_user() in ua_call()
}

// ---- checking what the app asks for ----
// where the kernel may WRITE for the app (file reads): its variables, stack and buffers, never its program code
static inline unsigned int box_end() { return UA_BASE + span_of(g_cur) * 0x400000u; }
static bool in_box(unsigned int p, unsigned int len) { return p >= UA_BSS && p < box_end() && len <= box_end() - p; }
// where the kernel may READ for the app (file writes): anywhere in the box (the app's own constants included)
#define UA_CLIP_MAX 4096
static char g_clip[UA_CLIP_MAX]; static int g_clip_n = 0;      // the shared clipboard (text only, up to 4 KB)
static bool in_box_ro(unsigned int p, unsigned int len) { return p >= UA_BASE && p < box_end() && len <= box_end() - p; }
// A file name coming from the app: absolute, printable, short, no "." or ".." parts, and not under /System (log-on data, settings).
static bool path_check(const char* in, char* out) {
    scopy_n(out, in, 200);
    if (out[0] != '/') return false;
    for (int i = 0; out[i]; i++) if ((unsigned char)out[i] < 32 || (unsigned char)out[i] > 126 || out[i] == '\\') return false;
    int i = 0;
    while (out[i]) {
        while (out[i] == '/') i++;
        char part[64]; int n = 0;
        while (out[i] && out[i] != '/') { if (n < 63) part[n] = out[i]; n++; i++; }
        if (n >= 63) return false;
        part[n] = 0;
        if (n == 0) continue;
        if (part[0] == '.' && (n == 1 || (n == 2 && part[1] == '.'))) return false;
    }
    const char* sys = "/system";
    int k = 0; while (sys[k] && (out[k] | 32) == sys[k]) k++;
    if (!sys[k] && (out[k] == 0 || out[k] == '/')) return false;
    return true;
}
static bool path_ok(char* out) { return path_check(MAIL->path, out); }
static bool is_root(const char* p) { for (int i = 0; p[i]; i++) if (p[i] != '/') return false; return true; }
static bool is_system_name(const char* n) { const char* s = "system"; int i = 0; for (; s[i]; i++) if ((n[i] | 32) != s[i]) return false; return n[i] == 0; }
static void last_part(const char* p, char* name, char* parent) {       // "/a/b/c" -> name "c", parent "/a/b"
    int n = 0; while (p[n]) n++;
    while (n > 1 && p[n - 1] == '/') n--;
    int s = n; while (s > 0 && p[s - 1] != '/') s--;
    int k = 0; for (int i = s; i < n && k < 63; i++) name[k++] = p[i]; name[k] = 0;
    int pl = s > 1 ? s - 1 : 1; for (int i = 0; i < pl; i++) parent[i] = p[i]; parent[pl] = 0;
}
static bool ensure_dirs(const char* p) {                  // makes the folders above the file when they do not exist yet
    unsigned int dir = fat_root();
    int i = 0;
    while (p[i]) {
        while (p[i] == '/') i++;
        char part[64]; int n = 0;
        while (p[i] && p[i] != '/' && n < 63) part[n++] = p[i++];
        part[n] = 0;
        if (!p[i]) break;                                 // the last part is the file name
        FatEntry e;
        if (fat_find(dir, part, &e)) { if (!(e.attr & FAT_DIR)) return false; dir = e.cluster; }
        else { unsigned int c; if (!fat_mkdir(dir, part, &c)) return false; dir = c; }
    }
    return true;
}

extern "C" void uapp_syscall(unsigned int* regs) {
    unsigned int num = regs[7];
    if (num == UAS_EXIT) {
        g_uapp_running = false; g_sbx_active = false;
        leave_user((int)regs[4]);
    }
    char p[256];
    if (num == UAS_TEXT_WIDTH) {
        MAIL->text[255] = 0;
        regs[7] = (unsigned int)gfx_text_width(MAIL->text);
    } else if (num == UAS_DATETIME) {
        int y, mo, d, h, mi, sec; shell_datetime(&y, &mo, &d, &h, &mi, &sec);        // local time: the Clock and Settings apps show it
        regs[7] = MAIL->a0 == 0 ? (unsigned int)(y * 512 + mo * 32 + d) : (unsigned int)(h * 4096 + mi * 64 + sec);
    } else if (num == UAS_DRIVE_OK) {
        regs[7] = fat_ok() ? 1 : 0;
    } else if (num == UAS_FILE_STAT) {
        FatEntry e;
        if (!fat_ok() || !path_ok(p) || !fat_resolve(p, &e)) regs[7] = (unsigned int)-1;
        else if (e.attr & FAT_DIR) regs[7] = (unsigned int)-2;
        else regs[7] = e.size > 0x7FFFFFFu ? 0x7FFFFFFu : e.size;
    } else if (num == UAS_FILE_READ) {
        unsigned int dest = (unsigned int)MAIL->a0, room = (unsigned int)MAIL->a1;
        if (!in_box(dest, room)) uapp_crash("bad file buffer", regs[8], dest);
        unsigned int got = 0;
        if (!fat_ok() || !path_ok(p) || room == 0 || !fat_read_file(p, (void*)phys(dest), room, &got)) regs[7] = (unsigned int)-1;
        else regs[7] = got;
    } else if (num == UAS_FILE_WRITE) {
        unsigned int src = (unsigned int)MAIL->a0, len = (unsigned int)MAIL->a1;
        if (len > 0x800000u || !in_box_ro(src, len)) uapp_crash("bad file buffer", regs[8], src);
        if (!fat_ok() || !path_ok(p) || !ensure_dirs(p) || !fat_write_file(p, (const void*)phys(src), len)) regs[7] = (unsigned int)-1;
        else regs[7] = 0;
    } else if (num == UAS_FILE_READ_AT) {
        unsigned int dest = (unsigned int)MAIL->a0, room = (unsigned int)MAIL->a1, off = (unsigned int)MAIL->a2;
        if (!in_box(dest, room)) uapp_crash("bad file buffer", regs[8], dest);
        FatEntry e;
        if (!fat_ok() || !path_ok(p) || !fat_resolve(p, &e) || (e.attr & FAT_DIR)) regs[7] = (unsigned int)-1;
        else if (off >= e.size || room == 0) regs[7] = 0;
        else { unsigned int n = e.size - off < room ? e.size - off : room; FatCursor cur = { 0, 0, 0 }; int got = fat_read(&cur, e.cluster, e.size, off, (void*)phys(dest), n); regs[7] = got < 0 ? (unsigned int)-1 : (unsigned int)got; }
    } else if (num == UAS_MEDIA_INFO) {
        int op = MAIL->a0, i = MAIL->a1; unsigned int dest = (unsigned int)MAIL->a2;
        int cnt = media_count();
        regs[7] = (unsigned int)-1;
        if (op == UAM_INIT) regs[7] = media_init() ? 1u : 0u;
        else if (op == UAM_COUNT) regs[7] = (unsigned int)cnt;
        else if (op == UAM_ENTRY) {
            if (!in_box(dest, sizeof(MediaEntry))) uapp_crash("bad media buffer", regs[8], dest);
            const MediaEntry* e = (i >= 0 && i < cnt) ? media_entry(i) : 0;
            if (e) { kcopy((void*)phys(dest), e, sizeof(MediaEntry)); regs[7] = 0; }
        } else if (op == UAM_FILE || op == UAM_PL_NAME) {
            const char* nm = op == UAM_FILE ? ((i >= 0 && i < cnt) ? media_file(i) : 0) : ((i >= 0 && i < media_playlist_count()) ? media_playlist_name(i) : 0);
            if (nm) { scopy_n(MAIL->text, nm, 64); regs[7] = 0; }
        } else if (op == UAM_PL_COUNT) regs[7] = (unsigned int)media_playlist_count();
    } else if (num == UAS_MEDIA_READ) {
        unsigned int dest = (unsigned int)MAIL->a0, n = (unsigned int)MAIL->a1, off = (unsigned int)MAIL->a2; int tr = MAIL->a3;
        if (n > 0x100000u || !in_box(dest, n)) uapp_crash("bad media buffer", regs[8], dest);
        regs[7] = (tr >= 0 && tr < media_count() && n > 0 && media_read(tr, off, (unsigned char*)phys(dest), n)) ? 1u : 0u;
    } else if (num == UAS_AUDIO) {
        int op = MAIL->a0, a = MAIL->a1; int r = 0;
        if (op == UAA_PLAY) { if (a < 0 || a >= media_count()) r = AUDIO_BAD_FILE; else { r = audio_play(a); if (r == AUDIO_OK) g_audio_owner = g_cur; } }
        else if (op == UAA_SEEK) audio_seek((unsigned)a);
        else if (op == UAA_MILLIS) r = (int)audio_millis();
        else if (op == UAA_LEVELS) { if (!in_box((unsigned int)a, 16)) uapp_crash("bad media buffer", regs[8], (unsigned int)a); audio_levels((unsigned char*)phys((unsigned int)a)); }
        else if (op == UAA_PAUSE) audio_pause(a != 0);
        else if (op == UAA_STOP) { audio_stop(); g_audio_owner = -1; }
        else if (op == UAA_PLAYING) r = audio_playing() ? 1 : 0;
        else if (op == UAA_PAUSED) r = audio_paused() ? 1 : 0;
        else if (op == UAA_TRACK) r = audio_track();
        else if (op == UAA_SECONDS) r = (int)audio_seconds();
        else if (op == UAA_TOTAL) r = (int)audio_total_seconds();
        else if (op == UAA_SETVOL) audio_set_volume(a);
        else if (op == UAA_VOL) r = audio_volume();
        else if (op == UAA_CARD) r = audio_card_found() ? 1 : 0;
        else if (op == UAA_FEED_RESET) { g_feed_off = (unsigned)a; g_feed_len = 0; g_feed_rs = g_feed_re = (unsigned)a; }
        else if (op == UAA_FEED_PUSH) {
            unsigned int src = (unsigned int)a, n = (unsigned int)MAIL->a2;
            if (n > sizeof(g_feed) || !in_box_ro(src, n)) uapp_crash("bad media buffer", regs[8], src);
            if (g_feed_len + n > sizeof(g_feed)) {                                   // full: forget what the card has already played
                unsigned keep_from = g_feed_rs > g_feed_off ? g_feed_rs : g_feed_off;
                if (keep_from > g_feed_off + g_feed_len) keep_from = g_feed_off + g_feed_len;
                unsigned drop = keep_from - g_feed_off;
                for (unsigned i = 0; i + drop < g_feed_len; i++) g_feed[i] = g_feed[i + drop];
                g_feed_off += drop; g_feed_len -= drop;
            }
            if (g_feed_len + n > sizeof(g_feed)) r = -1;
            else { kcopy(g_feed + g_feed_len, (const void*)phys(src), n); g_feed_len += n; r = (int)n; }
        }
        else if (op == UAA_FEED_BEGIN) { r = audio_play_feed((unsigned)a, (unsigned)MAIL->a2, (unsigned)MAIL->a3, g_feed_off, feed_cb); if (r == AUDIO_OK) g_audio_owner = g_cur; }
        else if (op == UAA_FEED_END) r = (int)(g_feed_off + g_feed_len);
        else if (op == UAA_FEED_REQ) r = (int)g_feed_re;
        regs[7] = (unsigned int)r;
    } else if (num == UAS_WRITE_BEGIN) {                      // start writing a (new or replaced) file piece by piece
        close_writer(g_cur);
        regs[7] = (unsigned int)-1;
        if (fat_ok() && path_ok(p) && ensure_dirs(p)) {
            fat_stamp_now();
            char folder[200]; int cut = 0; for (int i = 0; p[i]; i++) if (p[i] == '/') cut = i;
            for (int i = 0; i < cut; i++) folder[i] = p[i];
            folder[cut] = 0; if (cut == 0) { folder[0] = '/'; folder[1] = 0; }
            FatEntry d;
            if (fat_resolve(folder, &d) && (d.attr & FAT_DIR) && fat_wopen(d.cluster, p + cut + 1, &g_wr[g_cur])) { g_wr_on[g_cur] = true; regs[7] = 0; }
        }
    } else if (num == UAS_NET_SEND || num == UAS_NET_RECV) {
        unsigned int buf = (unsigned int)MAIL->a0; int n = MAIL->a1;
        if (n < 1 || n > 16700) { regs[7] = (unsigned int)-1; return; }
        if (num == UAS_NET_SEND ? !in_box_ro(buf, (unsigned int)n) : !in_box(buf, (unsigned int)n)) uapp_crash("bad network buffer", regs[8], buf);
        if (g_net_h < 0 || (int)(ticks - g_net_deadline) > 0) { regs[7] = (unsigned int)-1; return; }       // not the secure-connection box, or out of time
        asm volatile ("sti");                                                     // the gate leaves interrupts off; the napping below needs the timer to tick
        int r = num == UAS_NET_SEND ? net_io_send(g_net_h, (const void*)phys(buf), n) : net_io_recv(g_net_h, (void*)phys(buf), n);
        asm volatile ("cli");
        g_sbx_cpu = 0; MAIL->ticks = ticks;                                       // waiting for the network is not the app's computing time
        regs[7] = (unsigned int)r;
    } else if (num == UAS_CLIP_SET) {
        unsigned int src = (unsigned int)MAIL->a0; int n = MAIL->a1;
        if (n < 0 || n > UA_CLIP_MAX || (n > 0 && !in_box_ro(src, (unsigned int)n))) uapp_crash("bad clipboard buffer", regs[8], src);
        for (int i = 0; i < n; i++) g_clip[i] = ((const char*)phys(src))[i];                  // one copy for the whole system, kept in the kernel
        g_clip_n = n; regs[7] = 0;
    } else if (num == UAS_CLIP_GET) {
        unsigned int dst = (unsigned int)MAIL->a0; int room = MAIL->a1;
        if (room < 0 || room > UA_CLIP_MAX || (room > 0 && !in_box(dst, (unsigned int)room))) uapp_crash("bad clipboard buffer", regs[8], dst);
        int n = g_clip_n < room ? g_clip_n : room;
        for (int i = 0; i < n; i++) ((char*)phys(dst))[i] = g_clip[i];
        regs[7] = (unsigned int)n;
    } else if (num == UAS_RANDOM) {
        unsigned int buf = (unsigned int)MAIL->a0; int n = MAIL->a1;
        if (n < 1 || n > 256 || !in_box(buf, (unsigned int)n)) uapp_crash("bad random buffer", regs[8], buf);
        crypto_random((void*)phys(buf), (unsigned int)n); regs[7] = 0;
    } else if (num == UAS_SYS) {
        int op = MAIL->a0; unsigned int a1 = (unsigned int)MAIL->a1, a2 = (unsigned int)MAIL->a2;
        regs[7] = (unsigned int)-1;
        if (op == UASY_GET) {
            if ((a1 & 3) || !in_box(a1, sizeof(UaSys))) uapp_crash("bad system buffer", regs[8], a1);
            UaSys* u = (UaSys*)phys(a1); kzero(u, sizeof(UaSys));
            u->ticks = ticks;
            unsigned int used = 0, avail = 0; for (SysBlock* b = heap_first; b; b = b->next) { if (b->free) avail += b->size; else used += b->size; }
            u->heap_used = used; u->heap_total = used + avail;
            int fc = 0; for (int i = 0; i < 16; i++) if (files[i].used) fc++;
            u->files_used = fc; u->disk_present = disk_present ? 1 : 0; u->mouse_present = mouse_present ? 1 : 0; u->sound_card = audio_card_found() ? 1 : 0;
            u->volume = audio_volume(); u->mouse = pointer_speed; u->wp_preset = g_cfg.wp_preset;
            u->fat_ok = fat_ok() ? 1 : 0;
            if (u->fat_ok) { u->fat_free_kb = fat_free_kb(); u->fat_total_kb = fat_total_kb(); scopy_n(u->label, fat_label(), 16); }
            scopy_n(u->os_name, os_name, 16); scopy_n(u->wp_path, g_cfg.wp_path, 128); scopy_n(u->aname, g_cfg.assist_name, 16);
            u->sec_login_gate = g_security.login_gate; u->sec_sandbox = g_security.sandbox; { int alive = 0; for (int i = 0; i < UA_SLOTS; i++) if (g_alive[i]) alive++; u->sec_sandboxed = alive; }   // programs running isolated right now: the live app boxes
           
            u->dark = gfx_dark ? 1 : 0; u->tz_min = g_cfg.tz_min; u->tz_dst = g_cfg.tz_dst; u->sec_encryption = g_security.encryption; u->sec_network = net_up() ? 2 : (net_present() ? 1 : 0); u->sec_firewall = net_present() ? 1 : 0;   /* live values: the firewall is part of the network stack */ scopy_n(u->sec_note, g_security.note, 48);
            regs[7] = 0;
        } else if (op == UASY_WIN_COUNT) regs[7] = (unsigned int)gwin_count();
        else if (op == UASY_WIN_AT) {
            if ((a2 & 3) || !in_box(a2, sizeof(UaSysWin))) uapp_crash("bad system buffer", regs[8], a2);
            if ((int)a1 >= 0 && (int)a1 < gwin_count()) {
                UaSysWin* w = (UaSysWin*)phys(a2); int app = gwin_app_at((int)a1);
                w->app = app; w->front = gwin_is_front((int)a1) ? 1 : 0; scopy_n(w->title, gwin_title(app), 32);
                const VIcon* ic = gwin_icon(app); kcopy(w->pal, ic->pal, sizeof(w->pal)); kcopy(w->px, ic->p16, sizeof(w->px));
                regs[7] = 0;
            }
        } else if (op == UASY_WIN_OPEN || op == UASY_WIN_CLOSE || op == UASY_WIN_MIN) {
            if ((int)a1 >= 0 && (int)a1 < GA_COUNT && g_sysq_n < 4) { g_sysq[g_sysq_n].op = op; g_sysq[g_sysq_n].app = (int)a1; g_sysq_n++; gwin_damage_rect(0, 0, 1, 1); regs[7] = 0; }
        } else if (op == UASY_SET_ANAME) {
            const char* nm = MAIL->text; int n = 0; bool ok = true;
            while (n < 16 && nm[n]) { if ((unsigned char)nm[n] < 32 || (unsigned char)nm[n] > 126) ok = false; n++; }
            if (ok && n >= 1 && n <= 15) { scopy_n(g_cfg.assist_name, nm, 16); cfg_save(); regs[7] = 0; }
        } else if (op == UASY_SET_VOL) { if ((int)a1 >= 0 && (int)a1 <= 15) { audio_set_volume((int)a1); g_cfg.volume = (int)a1; cfg_save(); regs[7] = 0; } }
        else if (op == UASY_SET_TZ) { if ((int)a1 >= -720 && (int)a1 <= 840) { g_cfg.tz_min = (int)a1; g_cfg.tz_dst = a2 ? 1 : 0; shell_set_timezone(g_cfg.tz_min, g_cfg.tz_dst); cfg_save(); gwin_damage_all(); regs[7] = 0; } }
        else if (op == UASY_SET_LOOK) { regs[7] = 0; }          // the look is fixed: Dark Pro
        else if (op == UASY_SET_LOOK + 1000) { gfx_dark = a1 != 0; g_cfg.dark = gfx_dark ? 1 : 0; if (g_cfg.wp_preset != 6) gfx_wallpaper_set_preset(g_cfg.wp_preset); cfg_save(); gwin_damage_all(); regs[7] = 0; }
        else if (op == UASY_SET_MOUSE) { if ((int)a1 >= 0 && (int)a1 <= 2) { g_cfg.mouse = (int)a1; pointer_speed = (int)a1; apply_pointer_speed(); cfg_save(); regs[7] = 0; } }
        else if (op == UASY_SET_WALL) { regs[7] = 0; }          // the wallpaper is fixed too
        else if (op == UASY_SET_WALL + 1000) { if ((int)a1 >= 0 && (int)a1 <= 5) { g_cfg.wp_preset = (int)a1; gfx_wallpaper_set_preset((int)a1); cfg_save(); gwin_damage_all(); regs[7] = 0; } }
        else if (op == UASY_SET_TIME) {
            if ((a1 & 3) || !in_box_ro(a1, 20)) uapp_crash("bad system buffer", regs[8], a1);
            const int* t = (const int*)phys(a1);
            if (t[0] >= 2000 && t[0] <= 2099 && t[1] >= 1 && t[1] <= 12 && t[2] >= 1 && t[2] <= 31 && t[3] >= 0 && t[3] <= 23 && t[4] >= 0 && t[4] <= 59) { shell_set_datetime(t[0], t[1], t[2], t[3], t[4]); regs[7] = 0; }
        } else if (op == UASY_BEEP) { if ((int)a1 >= 100 && (int)a1 <= 4000 && (int)a2 >= 1 && (int)a2 <= 50) { beep(a1, a2); regs[7] = 0; } }
    } else if (num == UAS_WRITE_PATCH) {
        unsigned int src = (unsigned int)MAIL->a0;
        if (!in_box_ro(src, 512)) uapp_crash("bad file buffer", regs[8], src);
        regs[7] = (g_wr_done[g_cur] && fat_wpatch_first(&g_wr[g_cur], (const void*)phys(src))) ? 0u : (unsigned int)-1;
    } else if (num == UAS_WRITE_DATA) {
        unsigned int src = (unsigned int)MAIL->a0, len = (unsigned int)MAIL->a1;
        if (len > 0x800000u || !in_box_ro(src, len)) uapp_crash("bad file buffer", regs[8], src);
        regs[7] = (g_wr_on[g_cur] && fat_wwrite(&g_wr[g_cur], (const void*)phys(src), len)) ? 0u : (unsigned int)-1;
    } else if (num == UAS_WRITE_END) {
        bool ok = g_wr_on[g_cur]; g_wr_on[g_cur] = false;
        if (ok && !fat_wclose(&g_wr[g_cur])) ok = false;
        g_wr_done[g_cur] = ok;
        regs[7] = ok ? 0u : (unsigned int)-1;
    } else if (num == UAS_FILE_LIST) {
        unsigned int dest = (unsigned int)MAIL->a0; int max = MAIL->a1, skip = MAIL->a2;
        if (max < 0 || max > 64 || skip < 0 || !in_box(dest, (unsigned int)max * (unsigned int)sizeof(UaDirEnt))) uapp_crash("bad file buffer", regs[8], dest);
        FatEntry e;
        if (!fat_ok() || !path_ok(p) || !fat_resolve(p, &e) || !(e.attr & FAT_DIR)) regs[7] = (unsigned int)-1;
        else {
            static FatEntry tmp[16];
            UaDirEnt* o = (UaDirEnt*)phys(dest);
            bool root = is_root(p);
            int got = 0, seen = 0, raw = 0;
            while (got < max) {
                int n = fat_list_range(e.cluster, raw, tmp, 16);
                if (n <= 0) break;
                raw += n;
                for (int i = 0; i < n && got < max; i++) {
                    if (root && is_system_name(tmp[i].name)) continue;           // the log-on data and settings folder is not shown
                    if (seen++ < skip) continue;
                    scopy_n(o[got].name, tmp[i].name, 64); o[got].attr = tmp[i].attr; o[got].size = tmp[i].size; o[got].date = tmp[i].date; o[got].time = tmp[i].time;
                    got++;
                }
            }
            regs[7] = (unsigned int)got;
        }
    } else if (num == UAS_FILE_MKDIR) {
        char q[210];
        if (!fat_ok() || !path_ok(p) || is_root(p)) regs[7] = (unsigned int)-1;
        else { int n = 0; while (p[n] && n < 200) { q[n] = p[n]; n++; } q[n++] = '/'; q[n++] = 'x'; q[n] = 0; fat_stamp_now(); regs[7] = ensure_dirs(q) ? 0 : (unsigned int)-1; }
    } else if (num == UAS_FILE_DELETE) {
        FatEntry e;
        if (!fat_ok() || !path_ok(p) || is_root(p) || !fat_resolve(p, &e)) regs[7] = (unsigned int)-1;
        else { fat_stamp_now(); regs[7] = fat_delete(&e) ? 0 : (unsigned int)-1; }
    } else if (num == UAS_FILE_RENAME) {
        FatEntry e; char nn[64]; MAIL->text[255] = 0; scopy_n(nn, MAIL->text, 64);
        bool bad = !fat_name_valid(nn);
        if (bad || !fat_ok() || !path_ok(p) || is_root(p) || !fat_resolve(p, &e)) regs[7] = (unsigned int)-1;
        else { fat_stamp_now(); regs[7] = fat_rename(&e, nn) ? 0 : (unsigned int)-1; }
    } else if (num == UAS_FILE_MOVE || num == UAS_FILE_COPY) {
        FatEntry e, d; char q[210]; MAIL->text[255] = 0;
        if (!fat_ok() || !path_ok(p) || is_root(p) || !path_check(MAIL->text, q) || !fat_resolve(p, &e)) regs[7] = (unsigned int)-1;
        else if (num == UAS_FILE_MOVE) {
            if (!fat_resolve(q, &d) || !(d.attr & FAT_DIR)) regs[7] = (unsigned int)-1;
            else { fat_stamp_now(); regs[7] = fat_move(&e, d.cluster) ? 0 : (unsigned int)-1; }
        } else {
            char name[64], parent[210]; last_part(q, name, parent);
            if (is_root(q) || !fat_name_valid(name) || !fat_resolve(parent, &d) || !(d.attr & FAT_DIR)) regs[7] = (unsigned int)-1;
            else { fat_stamp_now(); regs[7] = fat_copy(&e, d.cluster, name) ? 0 : (unsigned int)-1; }
        }
    } else if (num == UAS_DRIVE_INFO) {
        if (!fat_ok()) regs[7] = 0;
        else if (MAIL->a0 == 0) regs[7] = fat_free_kb();
        else if (MAIL->a0 == 1) regs[7] = fat_total_kb();
        else { scopy_n(MAIL->text, fat_label(), 64); int n = 0; while (MAIL->text[n]) n++; regs[7] = (unsigned int)n; }
    } else if (num == UAS_OPEN_APP) {
        int app = MAIL->a0; bool ok = false;
        if (app == GA_MEDIA) {                                            // the Media Player takes just a file name
            scopy_n(g_open_path, MAIL->path, 64);
            ok = g_open_path[0] != 0;
            for (int i = 0; g_open_path[i]; i++) if ((unsigned char)g_open_path[i] < 32 || g_open_path[i] == '/' || g_open_path[i] == '\\') ok = false;
        } else if ((app == GA_PICTURES || app == GA_NOTEPAD || app == GA_CODE) && path_ok(p)) { scopy_n(g_open_path, p, 200); ok = true; }
        if (ok) { g_open_app = app; regs[7] = 0; } else regs[7] = (unsigned int)-1;
    } else if (num == UAS_WALLPAPER) {
        unsigned int px = (unsigned int)MAIL->a0; int w = MAIL->a1, h = MAIL->a2, st = MAIL->a3;
        if (w < 1 || h < 1 || w > 4096 || h > 4096 || st < w || st > 4096 || (px & 3) || !in_box_ro(px, (unsigned int)st * (unsigned int)h * 4u)) uapp_crash("bad picture buffer", regs[8], px);
        if (true || !path_ok(p)) regs[7] = (unsigned int)-1;      // the wallpaper is fixed: Pictures can not change it
        else {
            gfx_wallpaper_from_pixels((const unsigned int*)phys(px), w, h, st);
            g_cfg.wp_preset = 6; scopy_n(g_cfg.wp_path, p, 128); cfg_save(); gwin_damage_all();
            regs[7] = 0;
        }
    } else {
        uapp_crash("forbidden system call", regs[8], num);
    }
}

// ---- boxes: which one is free, is the memory really there ----
static bool slot_ram_ok(int k) {
    if (g_ram_state[k] == 0) {
        volatile unsigned int* a = (volatile unsigned int*)(UA_SLOT_PHYS(k) + 0x400000u - 4);
        volatile unsigned int* b = (volatile unsigned int*)UA_SLOT_PHYS(k);
        unsigned int sa = *a, sb = *b;
        *a = 0xA5C33C5Au; *b = 0x12345678u;
        bool ok = (*a == 0xA5C33C5Au && *b == 0x12345678u);
        *a = sa; *b = sb;
        g_ram_state[k] = ok ? 1 : -1;
    }
    return g_ram_state[k] > 0;
}
bool uapp_ready() { return g_cr3_slot[0] != 0 && g_pae_on && slot_ram_ok(0); }
int uapp_alloc(int span) {                                 // a free box (span 2 or 4: that many boxes in a row, starting on an even slot), or -1 (no PAE/NX, no memory, all in use)
    if (!uapp_ready()) return -1;
    if (span < 1) span = 1;
    for (int k = 0; k < UA_SLOTS; k++) {
        if (span > 1 && (k & 1)) continue;                   // found by testing: at an odd slot an 8 MB box saw a different mailbox than the kernel
        if (k + span > UA_SLOTS) continue;
        bool ok = true;
        for (int j = 0; j < span; j++) if (g_used[k + j] || !slot_ram_ok(k + j)) ok = false;
        if (!ok) continue;
        for (int j = 0; j < span; j++) g_used[k + j] = true;
        g_span[k] = (unsigned char)span; g_alive[k] = false; g_why[k][0] = 0; return k;
    }
    return -1;
}
void uapp_free(int k) { if (k >= 0 && k < UA_SLOTS) { close_writer(k); audio_release(k); for (unsigned j = 0; j < span_of(k) && k + (int)j < UA_SLOTS; j++) g_used[k + j] = false; g_span[k] = 1; g_alive[k] = false; } }
bool uapp_alive(int k) { return k >= 0 && k < UA_SLOTS && g_alive[k]; }
const char* uapp_why(int k) { return (k >= 0 && k < UA_SLOTS) ? g_why[k] : ""; }
void uapp_stop(int k) { if (k >= 0 && k < UA_SLOTS) g_alive[k] = false; }

static int ua_call(unsigned int cmd) {
    UaMail* m = MAIL;
    m->cmd = cmd; m->ret = 0; m->ticks = ticks;
    unsigned int g = 0; crypto_random(&g, sizeof(g)); m->guard = g & ~0xFFu;       // fresh stack canary for every call
    g_sbx_cpu = 0; g_sbx_cpu_limit = 300;                                           // 3 seconds of app time for one event
    g_sbx_active = true; g_uapp_running = true;
    int rc = enter_user(UA_BASE, UA_STACK_TOP, g_cr3_slot[g_cur]);
    g_uapp_running = false; g_sbx_active = false;
    if (rc != 0) { g_alive[g_cur] = false; g_open_app = -1; g_sysq_n = 0; return -1; }
    int ret = m->ret;
    if (g_open_app >= 0) {                                                   // the app asked for a file to be opened in another app: do it now, from the kernel
        int app = g_open_app; g_open_app = -1;
        char* pp = g_open_path;
        if (app == GA_MEDIA) { media_request_file(pp); gwin_open(GA_MEDIA); }
        else if (app == GA_NOTEPAD) { notepad_request_file(pp); gwin_open(GA_NOTEPAD); }
        else if (app == GA_CODE) { code_request_file(pp); gwin_open(GA_CODE); }
        else if (app == GA_PICTURES) {
            char dp[200], nm[64]; last_part(pp, nm, dp);
            FatEntry d;
            if (fat_ok() && fat_resolve(dp, &d)) { pictures_request_file(d.cluster, nm, dp); gwin_open(GA_PICTURES); }
        }
        ret = 1;
    }
    return ret;
}

bool uapp_start(int k, const unsigned char* image, unsigned int size, unsigned int text_end) {
    if (k < 0 || k >= UA_SLOTS || !g_used[k]) return false;
    g_cur = k; g_alive[k] = false; g_why[k][0] = 0;
    if (!uapp_ready() || size > UA_BSS - UA_BASE || text_end > UA_BSS) return false;
    close_writer(k); audio_release(k);
    uapp_map_text(k, text_end, (int)span_of(k));
    kzero((void*)UA_SLOT_PHYS(k), span_of(k) * 0x400000u);
    kcopy((void*)UA_SLOT_PHYS(k), image, size);
    MAIL->magic = UA_MAGIC;
    MAIL->heap_lo = UA_DATA; MAIL->heap_hi = UA_BASE + span_of(k) * 0x400000u;
    g_alive[k] = true;
    if (ua_call(UA_INIT) != 1) { g_alive[k] = false; if (!g_why[k][0]) scopy_n(g_why[k], "did not start", sizeof(g_why[0])); return false; }
    return true;
}

int uapp_event(int k, unsigned int cmd, int a0, int a1, int a2, int a3) {
    if (!uapp_alive(k)) return -1;
    g_cur = k;
    MAIL->a0 = a0; MAIL->a1 = a1; MAIL->a2 = a2; MAIL->a3 = (shift_held ? 1 : 0) | (ctrl_held ? 2 : 0); (void)a3;      // a3: the keyboard modifiers
    return ua_call(cmd);
}
bool uapp_open_path(int k, const char* path) {
    if (!uapp_alive(k)) return false;
    g_cur = k;
    scopy_n(MAIL->path, path, sizeof(MAIL->path));
    return ua_call(UA_OPEN) >= 0;
}

// ---- drawing the app's commands. Every number is checked; everything is clipped to the app's window ----
bool uapp_draw(int k, int cx, int cy, int cw, int ch) {
    if (!uapp_alive(k)) return false;
    g_cur = k;
    MAIL->a0 = cw; MAIL->a1 = ch;
    MAIL->ncmd = 0;
    if (ua_call(UA_DRAW) < 0) return false;
    UaMail* m = MAIL;
    unsigned int n = m->ncmd;
    if (n > UA_NCMD) n = UA_NCMD;
    gfx_clip(cx, cy, cw, ch);                                              // nothing may be drawn outside the client area
    unsigned int i = 0;
    #define NEED(k_) if (i + (k_) > n) break
    #define C(v, lo, hi) clampi((v), (lo), (hi))
    #define XY int x = C(m->cmds[i], -8192, 8192), y = C(m->cmds[i + 1], -8192, 8192)
    #define XYWH XY; int w = C(m->cmds[i + 2], 0, 8192), h = C(m->cmds[i + 3], 0, 8192)
    #define COL(j) ((unsigned int)m->cmds[i + (j)] & 0xFFFFFFu)
    while (i < n) {
        int op = m->cmds[i++];
        if (op == UAC_FILL) { NEED(5); XYWH; gfx_fill(cx + x, cy + y, w, h, COL(4)); i += 5; }
        else if (op == UAC_RECT) { NEED(5); XYWH; gfx_rect(cx + x, cy + y, w, h, COL(4)); i += 5; }
        else if (op == UAC_HLINE) { NEED(4); XY; int w = C(m->cmds[i + 2], 0, 8192); gfx_hline(cx + x, cy + y, w, COL(3)); i += 4; }
        else if (op == UAC_VLINE) { NEED(4); XY; int h = C(m->cmds[i + 2], 0, 8192); gfx_vline(cx + x, cy + y, h, COL(3)); i += 4; }
        else if (op == UAC_PIXEL) { NEED(3); XY; gfx_pixel(cx + x, cy + y, COL(2)); i += 3; }
        else if (op == UAC_BEVEL) { NEED(5); XYWH; gfx_bevel(cx + x, cy + y, w, h, C(m->cmds[i + 4], 0, 4)); i += 5; }
        else if (op == UAC_GRAD_V) { NEED(6); XYWH; gfx_gradient_v(cx + x, cy + y, w, h, COL(4), COL(5)); i += 6; }
        else if (op == UAC_GRAD_H) { NEED(6); XYWH; gfx_gradient_h(cx + x, cy + y, w, h, COL(4), COL(5)); i += 6; }
        else if (op == UAC_BLEND) { NEED(6); XYWH; gfx_blend(cx + x, cy + y, w, h, COL(4), C(m->cmds[i + 5], 0, 256)); i += 6; }
        else if (op == UAC_BLEND_GV) { NEED(10); XYWH; gfx_blend_gv(cx + x, cy + y, w, h, COL(4), COL(5), C(m->cmds[i + 6], 0, 256), C(m->cmds[i + 7], 0, 256), C(m->cmds[i + 8], 0, 5), C(m->cmds[i + 9], 0, 5)); i += 10; }
        else if (op == UAC_TEXT || op == UAC_TEXT_BOLD) {
            NEED(5);
            XY; unsigned int col = COL(2);
            long bg = m->cmds[i + 3] < 0 ? -1L : (long)COL(3);
            unsigned int off = (unsigned int)m->cmds[i + 4]; i += 5;
            if (off >= UA_POOL) break;
            char t[200]; unsigned int q = 0;
            while (q < sizeof(t) - 1 && off + q < UA_POOL && m->pool[off + q]) { unsigned char cc = (unsigned char)m->pool[off + q]; t[q] = (cc < 32 && cc != 0) ? ' ' : (char)cc; q++; }
            t[q] = 0;
            if (op == UAC_TEXT) gfx_text(cx + x, cy + y, t, col, bg); else gfx_text_bold(cx + x, cy + y, t, col, bg);
        }
        else if (op == UAC_CHAR) { NEED(5); XY; gfx_char(cx + x, cy + y, (unsigned char)m->cmds[i + 2], COL(3), m->cmds[i + 4] < 0 ? -1L : (long)COL(4)); i += 5; }
        else if (op == UAC_CHAR_SCALED) { NEED(5); XY; gfx_char_scaled(cx + x, cy + y, (unsigned char)m->cmds[i + 2], COL(3), C(m->cmds[i + 4], 1, 16)); i += 5; }
        else if (op == UAC_SPRITE) {                                        // a palette16 picture that lives in the app's box: the kernel checks it lies inside
            NEED(6); XY;
            unsigned int ptr = (unsigned int)m->cmds[i + 2]; int w = C(m->cmds[i + 3], 0, 256), h = C(m->cmds[i + 4], 0, 256), sc = C(m->cmds[i + 5], 1, 16); i += 6;
            if (w * h == 0 || !in_box_ro(ptr, (unsigned int)(w * h))) continue;
            if (sc == 1) gfx_sprite(cx + x, cy + y, (const unsigned char*)phys(ptr), w, h);
            else gfx_sprite_scaled(cx + x, cy + y, (const unsigned char*)phys(ptr), w, h, sc);
        }
        else if (op == UAC_ICON) {
            NEED(6); XY;
            unsigned int pal = (unsigned int)m->cmds[i + 2], px = (unsigned int)m->cmds[i + 3]; int w = C(m->cmds[i + 4], 0, 256), h = C(m->cmds[i + 5], 0, 256); i += 6;
            if (w * h == 0 || !in_box_ro(pal, 1024) || !in_box_ro(px, (unsigned int)(w * h))) continue;
            gfx_icon(cx + x, cy + y, (const unsigned int*)phys(pal), (const unsigned char*)phys(px), w, h);
        }
        else if (op == UAC_BLIT) {                                          // a picture of 0x00RRGGBB pixels inside the box, stretched into x,y,w,h
            NEED(8); XYWH;
            unsigned int ptr = (unsigned int)m->cmds[i + 4]; int sw = C(m->cmds[i + 5], 0, 4096), sh = C(m->cmds[i + 6], 0, 4096), st = C(m->cmds[i + 7], 0, 4096); i += 8;
            if (sw == 0 || sh == 0 || st < sw || (ptr & 3) || !in_box_ro(ptr, (unsigned int)st * (unsigned int)sh * 4u)) continue;
            gfx_blit_scaled(cx + x, cy + y, w, h, (const unsigned int*)phys(ptr), sw, sh, st);
        }
        else if (op == UAC_CLIP) {                                          // inside the window only: the rectangle is cut to the window first
            NEED(4);
            int x0 = C(m->cmds[i], 0, cw), y0 = C(m->cmds[i + 1], 0, ch);
            int x1 = C(m->cmds[i] + C(m->cmds[i + 2], 0, 8192), 0, cw), y1 = C(m->cmds[i + 1] + C(m->cmds[i + 3], 0, 8192), 0, ch);
            i += 4;
            gfx_noclip(); gfx_clip(cx + x0, cy + y0, x1 - x0, y1 - y0);
        }
        else if (op == UAC_NOCLIP) { gfx_noclip(); gfx_clip(cx, cy, cw, ch); }
        else break;                                                         // unknown command: ignore the rest
    }
    #undef NEED
    #undef C
    #undef XY
    #undef XYWH
    #undef COL
    gfx_noclip();
    return true;
}
bool uapp_wants_fast(int k) {                                              // does the app in box k want to be redrawn 20 times a second?
    if (k < 0 || k >= UA_SLOTS || !g_alive[k]) return false;
    return ((UaMail*)(UA_SLOT_PHYS(k) + (UA_MAIL - UA_BASE)))->fast != 0;
}

// ---- the secure-connection box (HTTPS) ----
// Runs one https fetch inside its own 8 MB box: handshake, certificate checks, encryption. Returns what net_fetch_https_port returns
// (bytes of page, or -3 connection problem, -5 TLS failed, -6 no free box). Everything the box returns is checked here; the page is untrusted data.
static int uapp_tls_fetch_inner(int h, const char* host, const char* path, unsigned int date, unsigned int time, char* out, int max, int* err, int* cert, bool* clean, char* text) {
    text[0] = 0; *clean = false;
    int k = uapp_alloc(2);
    if (k < 0) { scopy_n(text, "The secure connection needs a free sandbox box. Close an app (Files, Pictures and the Assistant use boxes) and try again.", 420); return -5; }
    if (!uapp_start(k, _binary_tls_app_bin_start, (unsigned int)(_binary_tls_app_bin_end - _binary_tls_app_bin_start), UA_TEXT_END_tls)) {
        uapp_free(k); scopy_n(text, "The secure-connection helper did not start.", 420); return -5;
    }
    g_cur = k;
    UaFetch* q = (UaFetch*)phys(UA_REQ);
    kzero(q, sizeof(UaFetch));
    scopy_n(q->host, host, sizeof(q->host)); scopy_n(q->path, path, sizeof(q->path));
    q->date = date; q->time = time; q->max = (unsigned int)max - 1;
    g_net_h = h; g_net_deadline = ticks + 2500;                                       // 25 seconds for everything, handshake included
    int ret = uapp_event(k, UA_FETCH, 0, 0, 0, 0);
    g_net_h = -1;
    int rc;
    if (ret < 0) { scopy_n(text, "The secure-connection helper was stopped by the safety system.", 420); *err = -103; rc = -5; }
    else {
        g_cur = k; q = (UaFetch*)phys(UA_REQ);
        rc = q->rc; *err = q->tls_err; *cert = q->tls_cert; *clean = q->clean != 0;
        for (int i = 0; i < 419 && q->errtext[i]; i++) { unsigned char ch = (unsigned char)q->errtext[i]; text[i] = (ch >= 32 && ch < 127) ? (char)ch : '?'; text[i + 1] = 0; }
        if (rc >= 0) {
            unsigned int len = q->len, data = q->data;
            if (len != (unsigned int)rc || len > q->max || !in_box_ro(data, len)) { rc = -5; *clean = false; scopy_n(text, "The secure-connection helper returned nonsense.", 420); }
            else if (len) kcopy(out, (const void*)phys(data), len);
        } else if (rc != -3 && rc != -5) rc = -5;                                  // only the two failure codes the caller knows
        if (rc == -5 && !text[0]) scopy_n(text, "The secure connection failed.", 420);
    }
    uapp_free(k);
    return rc;
}

// The page renderer (another ring 3 box) calls this from inside its own download request, so a box is already "running" when this starts one.
// Save everything the box switch overwrites and put it back, or the renderer would return to the wrong place with the wrong page tables.
extern "C" void user_ctx_save(unsigned int* out);
extern "C" void user_ctx_restore(const unsigned int* in);
extern volatile bool g_uapp_running;
int uapp_tls_fetch(int h, const char* host, const char* path, unsigned int date, unsigned int time, char* out, int max, int* err, int* cert, bool* clean, char* text) {
    unsigned int ctx[3]; user_ctx_save(ctx);
    bool was_active = g_sbx_active, was_uapp = g_uapp_running; unsigned int was_cpu = g_sbx_cpu, was_lim = g_sbx_cpu_limit; int was_cur = g_cur;
    int rc = uapp_tls_fetch_inner(h, host, path, date, time, out, max, err, cert, clean, text);
    g_cur = was_cur; g_sbx_cpu = was_cpu; g_sbx_cpu_limit = was_lim; g_uapp_running = was_uapp; g_sbx_active = was_active;
    user_ctx_restore(ctx);
    return rc;
}
