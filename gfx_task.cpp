// XIE text apps as windows: a tiny COOPERATIVE coroutine runtime.
//
// Notes, Files, Terminal, Snake and Settings are old "blocking" functions: they loop on read_key() until the
// user presses Esc. To run several of them at once, each one gets its own stack and its own 80x25 text screen.
// The desktop (shell loop) "resumes" an app when something happened for it (a key, a click, time passed); the
// app runs until it calls read_key() with nothing to read and then "yields" back to the desktop.
// Switching only ever happens from normal code (never inside an interrupt handler).
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_text.h"
#include "gfx_task.h"

// ---- things that live in kernel.cpp ----
class Terminal;                          // only a pointer is needed here
void* kmalloc(unsigned int size);
void kfree(void* p);
void beep(unsigned int frequency, unsigned int hundredths);
void draw_clock();                       // writes mm:ss into text_buf at row clock_row, column 75
extern "C" void kt_term_init(void* term, void* screen);
extern "C" void kt_run_app(int app, void* term);
extern "C" void kt_cleanup(void* shadow);
extern volatile unsigned short* text_buf;
extern Terminal* g_term;
extern int clock_row;
extern char* edit_buffer;                // shared by Notes and the Terminal's "edit": swapped per app
extern volatile bool mouse_listening;
extern volatile unsigned int ticks;

#define NAPPS 5                          // app index = GA_xxx - GA_NOTES
#define QN 32                            // events per app queue
#define STACK_BYTES 65536
#define BORDER_X 4                       // client origin inside the window frame (same numbers as gfx_win.cpp BORDER / CLIENT_DY)
#define CLIENT_DY 24

enum { S_FREE = 0, S_ALIVE = 1, S_DONE = 2 };

struct Ev { int code; int x; int y; };

struct TextApp {
    int state;
    __UINTPTR_TYPE__ esp;                // saved stack pointer of the app while it is not running
    __UINTPTR_TYPE__ caller_esp;         // saved stack pointer of the desktop while the app runs
    unsigned char* stack;
    unsigned short* shadow;              // its private 80x25 screen
    unsigned int term_mem[8];            // storage for the app's Terminal object (16 bytes used)
    Ev q[QN];
    int qh, qt;                          // queue head (next to read) and tail (next free slot)
    bool timed;                          // app waits for the clock (wake tick below), not for a key
    unsigned int wake;
    bool listening;                      // the app asked for mouse events (mouse_listening) the last time it waited
    bool closing;                        // the window is being closed: do not wait for time any more
    int cx, cy;                          // screen position of the client area (top-left pixel)
    int caret_row, caret_col;
    bool caret_on;
    char* edit_buf;                      // this app's copy of the kernel global edit_buffer
    unsigned int seen_hash;              // screen state at the last textwin_take_dirty()
};

static TextApp tapp[NAPPS];

volatile int co_current = -1;
int co_mx = 0, co_my = 0;

// ---- the context switch ----
// co_switch(&save, to): push the registers the C++ ABI says we must keep, store esp in *save,
// load the other stack pointer, pop the other side's registers and "return" into it.
extern "C" void co_switch(__UINTPTR_TYPE__* save_esp, __UINTPTR_TYPE__ new_esp);
#ifdef __x86_64__
// 64-bit version: the ABI says rbx, rbp and r12-r15 must be kept; the two arguments arrive in rdi and rsi.
asm(
    ".text\n"
    ".globl co_switch\n"
    "co_switch:\n"
    "    pushq %rbx\n"
    "    pushq %rbp\n"
    "    pushq %r12\n"
    "    pushq %r13\n"
    "    pushq %r14\n"
    "    pushq %r15\n"
    "    movq %rsp, (%rdi)\n"
    "    movq %rsi, %rsp\n"
    "    popq %r15\n"
    "    popq %r14\n"
    "    popq %r13\n"
    "    popq %r12\n"
    "    popq %rbp\n"
    "    popq %rbx\n"
    "    ret\n"
);
#else
asm(
    ".text\n"
    ".globl co_switch\n"
    "co_switch:\n"
    "    movl 4(%esp), %eax\n"
    "    movl 8(%esp), %edx\n"
    "    pushl %ebx\n"
    "    pushl %esi\n"
    "    pushl %edi\n"
    "    pushl %ebp\n"
    "    movl %esp, (%eax)\n"
    "    movl %edx, %esp\n"
    "    popl %ebp\n"
    "    popl %edi\n"
    "    popl %esi\n"
    "    popl %ebx\n"
    "    ret\n"
);
#endif

// First code that runs on a new app stack.
static void co_entry() {
    int i = co_current;
    kt_run_app(i, tapp[i].term_mem);     // returns when the user leaves the app (Esc, exit...)
    tapp[i].state = S_DONE;
    while (true) {
        co_switch(&tapp[i].esp, tapp[i].caller_esp);   // never resumed again
    }
}

// Called by the app (from inside kt_run_app): go back to the desktop until resumed.
static void co_yield() {
    int i = co_current;
    co_switch(&tapp[i].esp, tapp[i].caller_esp);
}

// ---- swapping the kernel globals the apps touch ----
struct DesktopSave {
    volatile unsigned short* text_buf;
    Terminal* g_term;
    int clock_row;
    bool active;
    bool listening;
    int caret_row, caret_col;
    bool caret_on;
    char* edit_buf;
    int tx, ty;
};
static DesktopSave ds;

// Run app i until it yields or finishes.
static void resume(int i) {
    TextApp& a = tapp[i];
    if (a.state != S_ALIVE || co_current >= 0) {
        return;
    }
    // remember the desktop's values
    ds.text_buf = text_buf;           ds.g_term = g_term;               ds.clock_row = clock_row;
    ds.active = gfx_text_active;      ds.listening = mouse_listening;   ds.caret_row = gfx_text_caret_row;
    ds.caret_col = gfx_text_caret_col; ds.caret_on = gfx_text_caret_on; ds.edit_buf = edit_buffer;
    ds.tx = gfx_text_x;               ds.ty = gfx_text_y;
    // install the app's values
    text_buf = a.shadow;              g_term = (Terminal*)a.term_mem;   clock_row = 0;
    gfx_text_active = true;           mouse_listening = a.listening;    gfx_text_caret_row = a.caret_row;
    gfx_text_caret_col = a.caret_col; gfx_text_caret_on = a.caret_on;   edit_buffer = a.edit_buf;
    gfx_text_x = a.cx;                gfx_text_y = a.cy;
    a.timed = false;
    co_current = i;
    co_switch(&a.caller_esp, a.esp);     // ... the app runs here ...
    co_current = -1;
    // keep the app's values, put the desktop's back
    a.listening = mouse_listening;
    a.caret_row = gfx_text_caret_row; a.caret_col = gfx_text_caret_col; a.caret_on = gfx_text_caret_on;
    a.edit_buf = edit_buffer;
    text_buf = ds.text_buf;           g_term = ds.g_term;               clock_row = ds.clock_row;
    gfx_text_active = ds.active;      mouse_listening = ds.listening;   gfx_text_caret_row = ds.caret_row;
    gfx_text_caret_col = ds.caret_col; gfx_text_caret_on = ds.caret_on; edit_buffer = ds.edit_buf;
    gfx_text_x = ds.tx;               gfx_text_y = ds.ty;
}

// ---- the app's event queue ----
static void push(int i, int code, int x, int y) {
    TextApp& a = tapp[i];
    int last = (a.qt + QN - 1) % QN;
    if (code == 6 && a.qh != a.qt && a.q[last].code == 6) {   // mouse moves: keep only the newest
        a.q[last].x = x;
        a.q[last].y = y;
        return;
    }
    int next = (a.qt + 1) % QN;
    if (next == a.qh) {
        return;                                              // queue full: drop
    }
    a.q[a.qt].code = code;
    a.q[a.qt].x = x;
    a.q[a.qt].y = y;
    a.qt = next;
}

int co_read_key() {
    int i = co_current;
    TextApp& a = tapp[i];
    while (true) {
        a.listening = mouse_listening;       // did the app ask for mouse events? (it sets mouse_listening before read_key)
        if (a.qh != a.qt) {
            Ev e = a.q[a.qh];
            a.qh = (a.qh + 1) % QN;
            if (e.code == 5 || e.code == 6 || e.code == 20) {
                co_mx = e.x;
                co_my = e.y;
            }
            return e.code;
        }
        a.timed = false;
        co_yield();
    }
}

int co_poll_key() {
    TextApp& a = tapp[co_current];
    while (a.qh != a.qt) {
        Ev e = a.q[a.qh];
        a.qh = (a.qh + 1) % QN;
        if (e.code != 5 && e.code != 6 && e.code != 20 && e.code != 7) {
            return e.code;
        }
    }
    return 0;
}

void co_flush_keys() {
    TextApp& a = tapp[co_current];
    a.qh = a.qt;
}

void co_sleep(unsigned int hundredths) {
    TextApp& a = tapp[co_current];
    if (a.closing) {
        return;
    }
    unsigned int wake = ticks + hundredths;
    while ((int)(ticks - wake) < 0) {
        a.timed = true;
        a.wake = wake;
        co_yield();
    }
}

void co_idle() {
    TextApp& a = tapp[co_current];
    a.timed = true;
    a.wake = ticks + 1;
    co_yield();
}

// ---- helpers for the window callbacks (gapp_textwin.cpp) ----
static bool is_front(int i) {
    int n = gwin_count();
    for (int k = 0; k < n; k++) {
        if (gwin_app_at(k) == GA_NOTES + i) {
            return gwin_is_front(k);
        }
    }
    return false;
}

bool textwin_caret_shown(int i) {
    TextApp& a = tapp[i];
    return a.caret_on && ((ticks / 50) % 2 == 0) && is_front(i);
}

static unsigned int screen_hash(int i) {
    TextApp& a = tapp[i];
    unsigned int h = 2166136261u;
    for (int k = 0; k < 80 * 25; k++) {
        h = (h ^ a.shadow[k]) * 16777619u;
    }
    if (textwin_caret_shown(i)) {
        h = (h ^ (unsigned int)(1 + a.caret_row * 80 + a.caret_col)) * 16777619u;
    }
    return h;
}

// ---- API used by gapp_textwin.cpp ----
void textwin_start(int i, int wx, int wy) {
    TextApp& a = tapp[i];
    a.stack = (unsigned char*)kmalloc(STACK_BYTES);
    a.shadow = (unsigned short*)kmalloc(80 * 25 * 2);
    a.qh = 0; a.qt = 0;
    a.timed = false; a.wake = 0; a.listening = false; a.closing = false;
    a.cx = wx + BORDER_X; a.cy = wy + CLIENT_DY;
    a.caret_row = 0; a.caret_col = 0; a.caret_on = true;
    a.edit_buf = 0;
    a.seen_hash = 0;
    if (a.stack == 0 || a.shadow == 0) {          // out of memory: window will be closed by the next pump
        a.state = S_DONE;
        return;
    }
    kt_term_init(a.term_mem, a.shadow);           // clears the private screen
    // Build the first stack frame so that the first co_switch "returns" into co_entry.
    __UINTPTR_TYPE__* top = (__UINTPTR_TYPE__*)(((__UINTPTR_TYPE__)(a.stack + STACK_BYTES)) & ~(__UINTPTR_TYPE__)15);
    top--; *top = 0;                              // fake return address of co_entry (never used)
    top--; *top = (__UINTPTR_TYPE__)co_entry;         // popped by the 'ret' in co_switch
#ifdef __x86_64__
    for (int r = 0; r < 6; r++) { top--; *top = 0; }   // rbx, rbp, r12, r13, r14, r15
#else
    top--; *top = 0;                              // ebx
    top--; *top = 0;                              // esi
    top--; *top = 0;                              // edi
    top--; *top = 0;                              // ebp
#endif
    a.esp = (__UINTPTR_TYPE__)top;
    a.state = S_ALIVE;
    beep(1400, 4);
    resume(i);                                    // run to the first read_key()
}

// Send one event to app i and let it react. Returns true if its screen changed.
bool textwin_send(int i, int code, int x, int y, int wx, int wy) {
    TextApp& a = tapp[i];
    if (a.state != S_ALIVE) {
        return false;
    }
    a.cx = wx + BORDER_X; a.cy = wy + CLIENT_DY;
    if (code == 5 || code == 6 || code == 20) {
        if (!a.listening) {
            return false;                         // this app never asked for the mouse
        }
    }
    unsigned int before = screen_hash(i);
    push(i, code, x, y);
    resume(i);
    return screen_hash(i) != before;
}

bool textwin_finished(int i) { return tapp[i].state == S_DONE; }

void textwin_draw(int i, int cx, int cy) {
    TextApp& a = tapp[i];
    a.cx = cx; a.cy = cy;
    if (a.shadow == 0) {
        gfx_fill(cx, cy, 640, 400, 0x000000);
        return;
    }
    gfx_text_render(a.shadow, cx, cy, textwin_caret_shown(i), a.caret_row, a.caret_col);
}

// once per second: let the clock in the app's top-right corner tick
void textwin_clock(int i) {
    TextApp& a = tapp[i];
    if (a.state == S_FREE || a.shadow == 0) {
        return;
    }
    volatile unsigned short* sb = text_buf;
    int sr = clock_row;
    text_buf = a.shadow;
    clock_row = 0;
    draw_clock();
    text_buf = sb;
    clock_row = sr;
}

// Window closed (X button, taskbar, or the app finished by itself).
void textwin_stop(int i) {
    TextApp& a = tapp[i];
    if (a.state == S_FREE) {
        return;
    }
    if (a.state == S_ALIVE) {
        a.closing = true;
        for (int n = 0; n < 20 && a.state == S_ALIVE; n++) {   // ask nicely: Esc lets Notes save its text
            push(i, 27, 0, 0);
            resume(i);
        }
        if (a.state == S_ALIVE && a.edit_buf != 0) {           // it would not stop: kill it, free its editor buffer
            kfree(a.edit_buf);
            a.edit_buf = 0;
        }
    }
    kt_cleanup(a.shadow);                          // stop spawned background tasks that draw on this screen
    kfree(a.stack);
    kfree(a.shadow);
    a.stack = 0;
    a.shadow = 0;
    a.state = S_FREE;
}

// ---- hooks the shell loop calls (gfx_task.h) ----
void textwin_pump_all() {
    for (int i = 0; i < NAPPS; i++) {
        TextApp& a = tapp[i];
        if (a.state == S_ALIVE && a.timed && (int)(ticks - a.wake) >= 0) {
            resume(i);
        }
    }
    for (int i = 0; i < NAPPS; i++) {
        if (tapp[i].state == S_DONE) {
            gwin_close(GA_NOTES + i);              // calls textwin_stop through the window's close handler
            if (tapp[i].state == S_DONE) {         // window was not open (should not happen): clean up anyway
                textwin_stop(i);
            }
        }
    }
}

bool textwin_take_dirty() {
    bool dirty = false;
    for (int i = 0; i < NAPPS; i++) {
        TextApp& a = tapp[i];
        if (a.state == S_FREE || a.shadow == 0) {
            continue;
        }
        unsigned int h = screen_hash(i);
        if (h != a.seen_hash) {
            a.seen_hash = h;
            dirty = true;
        }
    }
    return dirty;
}

bool textwin_fast() {
    for (int i = 0; i < NAPPS; i++) {
        TextApp& a = tapp[i];
        if (a.state == S_ALIVE && a.timed && !a.closing) {
            return true;                           // Snake or wait_ticks pending
        }
        if (a.state == S_ALIVE && a.caret_on && is_front(i)) {
            return true;                           // caret blink needs ~10 wakes per second
        }
    }
    return false;
}
