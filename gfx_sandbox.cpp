// XIE browser sandbox, KERNEL side (ring 0). Read sbx.h first.
//
// This file replaces the web page engine inside the kernel by a "proxy": gapp_browser.cpp still calls html_load(), html_draw(),
// html_link_at() ... exactly as before, but each call is turned into a command for the renderer program (sbx_main.cpp), which runs
// in ring 3 inside a 24 MB box. The kernel treats everything that comes back as hostile:
//   * numbers are range-checked, texts are cut to length and cleaned,
//   * pixels are only copied to the screen (a bounded copy),
//   * the renderer's requests for downloads are checked by the kernel (same site, few files, size limit) and done by the kernel.
// A renderer that crashes, breaks a rule or loops for too long is stopped by the CPU or by the watchdog; the browser then shows
// a message and the next page starts a fresh renderer.
#include "sbx.h"
#include "gfx.h"
#include "gfx_web.h"

extern "C" int enter_user(unsigned int entry, unsigned int user_esp, unsigned int page_dir);
extern "C" void leave_user(int code);
extern "C" void crypto_random(void* buf, unsigned int n);
extern volatile unsigned int ticks;
const unsigned char* gfx_font_bits(unsigned char ch);
extern "C" const unsigned char _binary_renderer_bin_start[];
extern "C" const unsigned char _binary_renderer_bin_end[];

extern "C" void smap_close();
extern "C" unsigned int g_cr3_s;       // the sandbox page tables (kernel.cpp builds them)
extern volatile bool g_uapp_running;   // gfx_uapp.cpp: a ring 3 APP (not the renderer) is running: it shares the hooks below
extern "C" void uapp_syscall(unsigned int* regs);
extern "C" void uapp_crash(const char* why, unsigned int eip, unsigned int addr);

volatile bool g_sbx_active = false;                 // true while the renderer (ring 3) is running
volatile unsigned int g_sbx_cpu = 0;                // ticks of ring 3 time used by the current command
volatile unsigned int g_sbx_cpu_limit = 2000;       // the watchdog stops the renderer when g_sbx_cpu goes above this (100 ticks = 1 second)

bool (*html_visited_cb)(const char* url) = 0;       // set by the browser (which addresses were visited)

#define MAIL ((SbxMail*)SB_MAIL)

static bool g_alive = false;                        // a renderer is running and ready for commands
static bool g_have_page = false;
static bool g_ram_checked = false, g_ram_ok = false;
static char g_why[64]; static unsigned int g_why_eip, g_why_addr;      // why the last renderer was stopped
static char g_page_url[SBX_URL_MAX];                // the address of the page being shown (kernel's own copy: the renderer cannot change it)
static unsigned int g_fetch_count, g_fetch_t0;
static HtmlInfo g_info;
static char g_linkurl[SBX_URL_MAX];
static int g_token;                                 // html_load returns the address of this: there is only ever one page

// ---- small helpers (the renderer's data is never trusted: every copy is bounded) ----
static void kcopy(void* d, const void* s, unsigned int n) { unsigned char* a = (unsigned char*)d; const unsigned char* b = (const unsigned char*)s; while (n--) *a++ = *b++; }
static void kzero(void* d, unsigned int n) { unsigned char* a = (unsigned char*)d; while (n--) *a++ = 0; }
static void scopy_n(char* d, const char* s, unsigned int max) { unsigned int i = 0; for (; i + 1 < max && s[i]; i++) d[i] = s[i]; d[i] = 0; }
static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
// copies text coming from the renderer: stops at max, and replaces anything that is not printable
static void clean_copy(char* d, const char* s, unsigned int max) {
    unsigned int i = 0;
    for (; i + 1 < max && s[i]; i++) { unsigned char c = (unsigned char)s[i]; d[i] = (c < 32 || c == 127) ? '?' : (char)c; }
    d[i] = 0;
}

// ---- called from kernel.cpp when the renderer misbehaves ----
extern "C" void sbx_crash(const char* why, unsigned int eip, unsigned int addr) {
    if (g_uapp_running) { uapp_crash(why, eip, addr); return; }
    scopy_n(g_why, why, sizeof(g_why));
    g_why_eip = eip; g_why_addr = addr;
    g_sbx_active = false;
    leave_user(-1);                                 // returns -1 from enter_user() inside sbx_call()
}

// The renderer's download request (system call 10). The kernel checks everything, downloads, and copies the bytes into the box.
static void do_fetch() {
    SbxFetch* f = &MAIL->fetch;
    char kurl[SBX_URL_MAX];
    scopy_n(kurl, f->url, sizeof(kurl));
    unsigned int dest = f->dest, cap = f->cap, maxlen = f->maxlen;
    f->len = 0; f->mime[0] = 0;
    // 1. where the bytes may go: only into the renderer's own heap
    if (dest < SB_HEAP || dest >= SB_HEAP_END || cap < 9 || cap > SB_HEAP_END - dest || maxlen > 2u * 1024 * 1024 || maxlen + 1 > cap) { f->rc = WEB_E_NONET; return; }
    // 2. whether it is allowed: a page may load only a few extra files, in a limited time, and only from its own site
    if (++g_fetch_count > 40 || (ticks - g_fetch_t0) > 3000) { f->rc = WEB_E_NONET; return; }
    if (!web_subresource_ok(g_page_url, kurl)) { f->rc = WEB_E_NOTFOUND; return; }
    unsigned char* data = 0; unsigned int len = 0; char mime[48];
    // A system call arrives with interrupts switched off. The network code needs the clock and the network card interrupts, so turn
    // them on for the download (the renderer is waiting anyway) and off again before going back.
    asm volatile ("sti" : : : "memory");
    int rc = web_fetch_ex(kurl, &data, &len, mime, sizeof(mime), maxlen);
    asm volatile ("cli" : : : "memory");
    if (rc == 0 && data && len + 1 <= cap) {
        kcopy((void*)dest, data, len);
        ((unsigned char*)dest)[len] = 0;
        f->len = len;
        scopy_n(f->mime, mime, sizeof(f->mime));
    } else if (rc == 0) {
        rc = WEB_E_TOOBIG;
    }
    if (data) web_free(data);
    f->rc = rc;
}

// the renderer's system calls
extern "C" void sbx_syscall(unsigned int* regs) {
    if (g_uapp_running) { uapp_syscall(regs); return; }
    unsigned int num = regs[7], arg = regs[4];
    if (num == 0) {                                 // exit(code): the command is finished
        g_sbx_active = false;
        leave_user((int)arg);
    } else if (num == 10) {                         // download a picture or style sheet
        if (arg != (__UINTPTR_TYPE__)&MAIL->fetch) sbx_crash("bad download request", regs[8], arg);
        do_fetch();
        regs[7] = 0;
    } else if (num == 11) {                         // has this address been visited?
        MAIL->visit_url[SBX_URL_MAX - 1] = 0;
        regs[7] = (html_visited_cb && html_visited_cb(MAIL->visit_url)) ? 1 : 0;
    } else {
        sbx_crash("forbidden system call", regs[8], num);
    }
}

// ---- starting and calling the renderer ----
// The box lives at 64..88 MB, so the machine needs at least 88 MB of RAM (XIE is started with 128 MB). Without it the writes below
// would go nowhere; test that instead of crashing.
static bool ram_ok() {
    if (!g_ram_checked) {
        g_ram_checked = true;
        volatile unsigned int* a = (volatile unsigned int*)(SB_END - 4);
        volatile unsigned int* b = (volatile unsigned int*)SB_BASE;
        *a = 0xA5C33C5Au; *b = 0x12345678u;
        g_ram_ok = (*a == 0xA5C33C5Au && *b == 0x12345678u);
    }
    return g_ram_ok;
}

static int sbx_call(unsigned int cmd) {
    SbxMail* m = MAIL;
    m->cmd = cmd; m->ret = 0; m->ticks = ticks;
    unsigned int g = 0; crypto_random(&g, sizeof(g)); m->guard = g & ~0xFFu;      // new stack canary every call (low byte 0: string overflows cannot copy it)
    g_sbx_cpu = 0;
    g_sbx_active = true;
    int rc = enter_user(SB_BASE, SB_STACK_TOP, g_cr3_s);
    smap_close();                                           // a stopped renderer may have left SMAP switched off
    g_sbx_active = false;
    if (rc != 0) { g_alive = false; g_have_page = false; return -1; }                  // stopped (crash, rule broken, watchdog, canary)
    return m->ret;
}

// (Re)starts the renderer: fresh code, fresh variables, fresh heap.
static bool sbx_start() {
    g_alive = false; g_have_page = false;
    if (!ram_ok()) return false;
    unsigned int size = (unsigned int)(_binary_renderer_bin_end - _binary_renderer_bin_start);
    if (size == 0 || size > SB_BSS - SB_BASE) return false;
    kcopy((void*)SB_BASE, _binary_renderer_bin_start, size);
    kzero((void*)(SB_BASE + size), SB_BSS - SB_BASE - size);
    kzero((void*)SB_BSS, SB_BSS_END - SB_BSS);
    kzero((void*)SB_MAIL, sizeof(SbxMail));
    SbxMail* m = MAIL;
    m->magic = SBX_MAGIC;
    for (int c = 0; c < 256; c++) kcopy(m->font + c * 16, gfx_font_bits((unsigned char)c), 16);
    g_sbx_cpu_limit = 500;
    if (sbx_call(SBX_INIT) != 1) return false;
    g_alive = true;
    return true;
}

static bool ensure() { return g_alive || sbx_start(); }

// ================================================================================================================
// the page engine API (gfx_html.h), implemented by asking the renderer
// ================================================================================================================
static const char kCrashPage[] =
    "<html><head><title>Page renderer stopped</title></head><body><h1>The page renderer was stopped</h1>"
    "<p>The part of XIE that reads web pages ran into a problem on this page and was shut down by the operating system. "
    "Nothing else was affected: your files, your keys and all other programs are safe.</p>"
    "<p>Go back, or open another page. A fresh renderer starts for the next page.</p></body></html>";

static void take_info() {
    const HtmlInfo* i = &MAIL->info;
    kcopy(&g_info, i, sizeof(g_info));
    g_info.title[sizeof(g_info.title) - 1] = 0; g_info.note[sizeof(g_info.note) - 1] = 0;
    clean_copy(g_info.title, MAIL->info.title, sizeof(g_info.title));
    clean_copy(g_info.note, MAIL->info.note, sizeof(g_info.note));
    g_info.height = clampi(g_info.height, 0, 2000000);
    g_info.nscripts = clampi(g_info.nscripts, 0, 1000000); g_info.nblocked = clampi(g_info.nblocked, 0, 1000000);
    g_info.nforms = clampi(g_info.nforms, 0, 1000000); g_info.nimages = clampi(g_info.nimages, 0, 1000000);
    g_info.nnodes = clampi(g_info.nnodes, 0, 100000000);
    g_info.truncated = g_info.truncated ? true : false;
    g_info.canvas &= 0xFFFFFF;
}

HtmlPage* html_load(const char* url, const unsigned char* data, unsigned int len, const char* mime) {
    if (len > SB_IN_MAX || !ensure()) return 0;
    SbxMail* m = MAIL;
    scopy_n(g_page_url, url, sizeof(g_page_url));
    scopy_n(m->url, url, sizeof(m->url)); scopy_n(m->mime, mime, sizeof(m->mime));
    kcopy((void*)SB_IN, data, len);
    m->a0 = (int)len;
    g_fetch_count = 0; g_fetch_t0 = ticks;
    g_sbx_cpu_limit = 2000;                                     // 20 seconds of renderer CPU time for one page
    int r = sbx_call(SBX_LOAD);
    if (r < 0) {                                                // the renderer was stopped while reading this page
        if (!sbx_start()) return 0;
        scopy_n(g_page_url, "about:renderer", sizeof(g_page_url));
        scopy_n(m->url, "about:renderer", sizeof(m->url)); scopy_n(m->mime, "text/html", sizeof(m->mime));
        unsigned int n = sizeof(kCrashPage) - 1;
        kcopy((void*)SB_IN, kCrashPage, n);
        m->a0 = (int)n;
        g_sbx_cpu_limit = 500;
        r = sbx_call(SBX_LOAD);
    }
    if (r != 1) return 0;
    take_info();
    g_have_page = true;
    return (HtmlPage*)&g_token;
}

void html_free(HtmlPage* p) {
    (void)p;
    if (g_alive && g_have_page) { g_sbx_cpu_limit = 500; sbx_call(SBX_FREE); }
    g_have_page = false;
}

const HtmlInfo* html_info(const HtmlPage* p) { (void)p; return &g_info; }

void html_draw(const HtmlPage* p, int x, int y, int w, int h, int scroll) {
    (void)p;
    if (w <= 0 || h <= 0) return;
    bool ok = false;
    if (g_alive && g_have_page) {
        int dw = w > SB_MAX_W ? SB_MAX_W : w, dh = h > SB_MAX_H ? SB_MAX_H : h;
        MAIL->a0 = dw; MAIL->a1 = dh; MAIL->a2 = scroll; MAIL->a3 = gfx_dark ? 1 : 0;   // Dark Pro: the page draws itself dark
        g_sbx_cpu_limit = 500;
        if (sbx_call(SBX_DRAW) == 1) { gfx_blit_scaled(x, y, dw, dh, (const unsigned int*)SB_OUT, dw, dh, dw); ok = true; }
    }
    if (!ok) {
        gfx_fill(x, y, w, h, gfx_dark ? 0x1A1416 : 0xFFF0F0);
        gfx_text(x + 12, y + 12, "The page renderer was stopped. Press Reload to start a new one.", gfx_dark ? 0xE07070 : 0x802020, -1);
    }
}

int html_link_at(const HtmlPage* p, int px, int py) {
    (void)p;
    if (!g_alive || !g_have_page) return -1;
    MAIL->a0 = px; MAIL->a1 = py; g_sbx_cpu_limit = 500;
    int r = sbx_call(SBX_LINK_AT);
    return (r < 0 || r > 1000000) ? -1 : r;
}

const char* html_link_url(const HtmlPage* p, int link) {
    (void)p;
    if (!g_alive || !g_have_page || link < 0) return 0;
    MAIL->a0 = link; g_sbx_cpu_limit = 500;
    if (sbx_call(SBX_LINK_URL) != 1) return 0;
    clean_copy(g_linkurl, MAIL->outstr, sizeof(g_linkurl));
    return g_linkurl;
}

int html_find_set(HtmlPage* p, const char* needle) {
    (void)p;
    if (!g_alive || !g_have_page) return 0;
    scopy_n(MAIL->text, needle, sizeof(MAIL->text)); g_sbx_cpu_limit = 500;
    return clampi(sbx_call(SBX_FIND_SET), 0, 1000000);
}

int html_find_go(HtmlPage* p, int k) {
    (void)p;
    if (!g_alive || !g_have_page) return -1;
    MAIL->a0 = k; g_sbx_cpu_limit = 500;
    int r = sbx_call(SBX_FIND_GO);
    return (r < -1 || r > g_info.height + 100000) ? -1 : r;
}

// For the Terminal command "security": the sandbox status in one line.
const char* sbx_status() {
    if (!ram_ok()) return "off: needs 128 MB of RAM";
    return g_alive ? "on: page renderer runs in ring 3" : "ready (starts with the first page)";
}
