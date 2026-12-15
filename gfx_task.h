// XIE text-app windows: hooks the desktop shell calls (implemented by gfx_task.cpp / gapp_textwin.cpp)
// and the tiny coroutine API that kernel.cpp uses inside read_key / poll_key / wait_ticks.
#ifndef GFX_TASK_H
#define GFX_TASK_H
extern volatile unsigned int wake_every_ticks;  // read_key() returns code 7 every this many ticks when wake_on_second is true (default 100 = once a second). Defined in kernel.cpp.
void textwin_pump_all();      // resume text apps that are waiting for time (wait_ticks / Snake), close windows of apps that finished. Call on every wake (code 7).
bool textwin_take_dirty();    // true if any text window's screen (or caret blink phase) changed since the last call
bool textwin_fast();          // true if some text app needs fast wakes (Snake running, wait_ticks pending, front text window blinking its caret)

// ---- coroutine API used by kernel.cpp (only meaningful while co_current >= 0) ----
extern volatile int co_current;   // index (0..4) of the text app whose code is running right now, or -1 = normal kernel/shell code
extern int co_mx, co_my;          // mouse position of the last mouse event, relative to the app's 640x400 client area (text_col()/text_row() use it)
int  co_read_key();               // blocking read: next event of the running app (yields to the shell while waiting)
int  co_poll_key();               // non-blocking: next KEY event (mouse events are skipped) or 0
void co_flush_keys();             // throw away everything queued for the running app
void co_sleep(unsigned int hundredths);   // wait without blocking the shell (wait_ticks)
void co_idle();                   // give the CPU back for about one tick (replaces "hlt" in polling loops)
#endif
