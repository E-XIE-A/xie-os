#include "sbx.h"
#include "sbx_layout.h"
#include "ua.h"
#include "ua_layout.h"            // written by build.sh: where the renderer's program code ends (SB_TEXT_END)
#include "api.h"
#include "gfx_usb.h"
#include "gfx_ahci.h"
#include "gfx_nvme.h"
#include "gfx_hda.h"
#include "gfx_install.h"
#include "gfx_acpi.h"
#include "gfx.h"
#include "gfx_text.h"
#include "gfx_shell.h"
#include "gfx_crypto.h"
#include "gfx_assist.h"
#include "gfx_net.h"
#include "gfx_fat.h"
#include "gfx_dlg.h"
#include "gfx_vol.h"
#include "gfx_uapp.h"
#include "gfx_blk.h"
#include "gfx_cfg.h"
#include "gfx_task.h"
#include "gfx_net.h"

// ---- text-mode emulation inside the pixel screen ----
volatile unsigned short* text_buf = (volatile unsigned short*)0xb8000;
bool gfx_text_active = false;
int gfx_text_caret_row = 0;
int gfx_text_caret_col = 0;
bool gfx_text_caret_on = false;

void text_setup() {
    if (gfx_ok) {
        text_buf = gfx_text_shadow;
    }
}

inline unsigned char inb(unsigned short port) {
    unsigned char value;
    asm volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

inline void outb(unsigned short port, unsigned char value) {
    asm volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

inline unsigned short inw(unsigned short port) {
    unsigned short value;
    asm volatile ("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

inline void outw(unsigned short port, unsigned short value) {
    asm volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

void power_off() {
    outw(0x604, 0x2000);
    outw(0xB004, 0x2000);
    while (true) {
        asm volatile ("cli");
        asm volatile ("hlt");
    }
}

void reboot_now() {
    asm volatile ("cli");
    for (int i = 0; i < 100000; i++) {
        if (!(inb(0x64) & 0x02)) {
            break;
        }
    }
    outb(0x64, 0xFE);
    while (true) {
        asm volatile ("hlt");
    }
}

class Terminal {
public:
    volatile unsigned short* screen;
    int row;
    int col;
    unsigned char color;

    void init() {
        screen = text_buf;
        color = 0x0f;
        clear();
    }

    void update_cursor() {
        gfx_text_caret_row = row;
        gfx_text_caret_col = col;
        unsigned short position = row * 80 + col;
        outb(0x3D4, 0x0F);
        outb(0x3D5, position & 0xFF);
        outb(0x3D4, 0x0E);
        outb(0x3D5, (position >> 8) & 0xFF);
    }

    void clear() {
        for (int i = 0; i < 80 * 25; i++) {
            screen[i] = (color << 8) | ' ';
        }
        row = 0;
        col = 0;
        update_cursor();
    }

    void scroll() {
        for (int i = 0; i < 80 * 24; i++) {
            screen[i] = screen[i + 80];
        }
        for (int i = 80 * 24; i < 80 * 25; i++) {
            screen[i] = (color << 8) | ' ';
        }
        row = 24;
    }

    void put_char(char c) {
        if (c == '\n') {
            col = 0;
            row++;
        } else if (c == '\b') {
            if (col > 0) {
                col--;
                screen[row * 80 + col] = (color << 8) | ' ';
            }
        } else {
            screen[row * 80 + col] = (color << 8) | (unsigned char)c;
            col++;
            if (col == 80) {
                col = 0;
                row++;
            }
        }
        if (row == 25) {
            scroll();
        }
        update_cursor();
    }

    void print(const char* text) {
        for (int i = 0; text[i] != 0; i++) {
            put_char(text[i]);
        }
    }
};

const char keymap[58] = {
    0, 0, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b', '\t',
    'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n', 0,
    'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0, '\\',
    'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0, '*', 0, ' '
};

const char keymap_shift[58] = {
    0, 0, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b', '\t',
    'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n', 0,
    'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0, '|',
    'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0, '*', 0, ' '
};

bool shift_held = false;
void gwin_cycle();         // gfx_win.cpp
bool alt_held = false;      // true while an Alt key is down (Alt+Tab switches windows)
bool ctrl_held = false;     // true while a Ctrl key is down (read by the Code editor for Ctrl+S, Ctrl+F ...)
bool extended = false;

struct IDTEntry {
    unsigned short offset_low;
    unsigned short selector;
    unsigned char zero;
    unsigned char type_attr;
    unsigned short offset_high;
#ifdef __x86_64__
    unsigned int offset_top;             // 64-bit gates are 16 bytes: the top 32 bits of the handler address, then 32 reserved bits.
    unsigned int reserved;               // (all our handlers live below 4 GB and the table starts zeroed, so both stay 0)
#endif
} __attribute__((packed));

struct IDTPointer {
    unsigned short limit;
#ifdef __x86_64__
    unsigned long long base;             // the table address is 64 bits wide in long mode
#else
    unsigned int base;
#endif
} __attribute__((packed));

// the IDT and GDT each get a whole 4 KB page to themselves, so they can be made read-only after boot (see lock_tables)
struct alignas(4096) IdtBox { IDTEntry e[256]; };
IdtBox g_idt_box;
#define idt g_idt_box.e
IDTPointer idt_pointer;

volatile unsigned char key_buffer[64];
volatile int key_head = 0;
volatile int key_tail = 0;

extern "C" void keyboard_stub();
extern "C" void spurious7_stub();
extern "C" void spurious15_stub();
// Crypto library (gfx_crypto.cpp): every key press / mouse packet feeds its random number pool with the exact CPU time.
extern "C" void crypto_entropy_event(unsigned int source);

extern "C" void kbd_push_scancode(unsigned char scancode) {      // used by the USB keyboard driver: same queue as the PS/2 keyboard
    int next = (key_head + 1) % 64;
    if (next != key_tail) {
        key_buffer[key_head] = scancode;
        key_head = next;
    }
}

extern "C" void keyboard_handler() {
    unsigned char status = inb(0x64);
    if ((status & 0x01) && !(status & 0x20)) {
        unsigned char scancode = inb(0x60);
        crypto_entropy_event(1);            // 1 = keyboard (timing is entropy for the CSPRNG)
        int next = (key_head + 1) % 64;
        if (next != key_tail) {
            key_buffer[key_head] = scancode;
            key_head = next;
        }
    }
    outb(0x20, 0x20);
}

volatile unsigned int mouse_packets = 0;
volatile int mouse_x = 360;
volatile int mouse_y = 200;
int text_col() {
    if (co_current >= 0) {
        return co_mx < 0 ? -1 : co_mx / 8;
    }
    if (gfx_text_active) {
        int v = mouse_x - gfx_text_x;
        return v < 0 ? -1 : v / 8;
    }
    return mouse_x / 9;
}

int text_row() {
    if (co_current >= 0) {
        return co_my < 0 ? -1 : co_my / 16;
    }
    if (gfx_text_active) {
        int v = mouse_y - gfx_text_y;
        return v < 0 ? -1 : v / 16;
    }
    return mouse_y / 16;
}

volatile int mouse_max_x = 719;
volatile int mouse_max_y = 399;
volatile int mouse_gain_num = 1;
volatile int mouse_gain_den = 1;
volatile int mouse_frac_x = 0;
volatile int mouse_frac_y = 0;
volatile bool mouse_prev_left = false;
volatile bool mouse_moved = false;
volatile bool mouse_clicked = false;
volatile bool mouse_released = false;
volatile bool mouse_listening = false;
volatile int mouse_cycle = 0;
unsigned char mouse_bytes[3];
bool mouse_present = false;

extern "C" void mouse_stub();

void mouse_apply(int dx, int dy, bool left) {          // dx right, dy UP; used by the PS/2 and the USB mouse
    int frac_x = mouse_frac_x + dx * mouse_gain_num;
    int frac_y = mouse_frac_y - dy * mouse_gain_num;
    int step_x = frac_x / mouse_gain_den;
    int step_y = frac_y / mouse_gain_den;
    mouse_frac_x = frac_x - step_x * mouse_gain_den;
    mouse_frac_y = frac_y - step_y * mouse_gain_den;
    int new_x = mouse_x + step_x;
    int new_y = mouse_y + step_y;
    if (new_x < 0) {
        new_x = 0;
    }
    if (new_x > mouse_max_x) {
        new_x = mouse_max_x;
    }
    if (new_y < 0) {
        new_y = 0;
    }
    if (new_y > mouse_max_y) {
        new_y = mouse_max_y;
    }
    if (new_x != mouse_x || new_y != mouse_y) {
        mouse_x = new_x;
        mouse_y = new_y;
        mouse_moved = true;
    }
    if (left && !mouse_prev_left) {
        mouse_clicked = true;
    }
    if (!left && mouse_prev_left) {
        mouse_released = true;
    }
    mouse_prev_left = left;
}

// The pointer moved by the keyboard (Alt+arrows): dx right, dy down, in pixels. Works with or without a mouse.
void pointer_nudge(int dx, int dy) {
    int nx = mouse_x + dx, ny = mouse_y + dy;
    if (nx < 0) nx = 0;
    if (nx > mouse_max_x) nx = mouse_max_x;
    if (ny < 0) ny = 0;
    if (ny > mouse_max_y) ny = mouse_max_y;
    if (nx != mouse_x || ny != mouse_y) { mouse_x = nx; mouse_y = ny; mouse_moved = true; }
}

extern "C" void mouse_handler() {
    unsigned char status = inb(0x64);
    if ((status & 0x01) && (status & 0x20)) {
        unsigned char data = inb(0x60);
        crypto_entropy_event(2);            // 2 = mouse
        if (mouse_cycle == 0 && !(data & 0x08)) {
            mouse_cycle = 0;
        } else {
            mouse_bytes[mouse_cycle] = data;
            mouse_cycle = mouse_cycle + 1;
            if (mouse_cycle == 3) {
                mouse_cycle = 0;
                unsigned char flags = mouse_bytes[0];
                mouse_packets = mouse_packets + 1;
                if (!(flags & 0xC0)) {
                    int dx = mouse_bytes[1];
                    int dy = mouse_bytes[2];
                    if (flags & 0x10) {
                        dx = dx - 256;
                    }
                    if (flags & 0x20) {
                        dy = dy - 256;
                    }
                    mouse_apply(dx, dy, (flags & 0x01) != 0);
                }
            }
        }
    }
    outb(0xA0, 0x20);
    outb(0x20, 0x20);
}

bool kbc_wait_write() {
    for (int i = 0; i < 100000; i++) {
        if (!(inb(0x64) & 0x02)) {
            return true;
        }
    }
    return false;
}

bool kbc_wait_read() {
    for (int i = 0; i < 100000; i++) {
        if (inb(0x64) & 0x01) {
            return true;
        }
    }
    return false;
}

bool mouse_send(unsigned char value) {
    if (!kbc_wait_write()) {
        return false;
    }
    outb(0x64, 0xD4);
    if (!kbc_wait_write()) {
        return false;
    }
    outb(0x60, value);
    if (!kbc_wait_read()) {
        return false;
    }
    return inb(0x60) == 0xFA;
}

void mouse_init() {
    for (int fl = 0; fl < 64 && (inb(0x64) & 1) && inb(0x64) != 0xFF; fl++) {
        inb(0x60);
    }
    if (!kbc_wait_write()) {
        return;
    }
    outb(0x64, 0xA8);
    if (!kbc_wait_write()) {
        return;
    }
    outb(0x64, 0x20);
    if (!kbc_wait_read()) {
        return;
    }
    unsigned char config = inb(0x60);
    config = config | 0x02;
    config = config & 0xDF;
    if (!kbc_wait_write()) {
        return;
    }
    outb(0x64, 0x60);
    if (!kbc_wait_write()) {
        return;
    }
    outb(0x60, config);
    if (!mouse_send(0xF6)) {
        return;
    }
    if (!mouse_send(0xF4)) {
        return;
    }
    mouse_present = true;
}

volatile unsigned int ticks = 0;

bool sound_enabled = true;
volatile unsigned int speaker_off_at = 0;

void speaker_tone(unsigned int frequency) {
    if (frequency < 20) {
        return;
    }
    unsigned int divisor = 1193182 / frequency;
    outb(0x43, 0xB6);
    outb(0x42, divisor & 0xFF);
    outb(0x42, (divisor >> 8) & 0xFF);
    outb(0x61, inb(0x61) | 3);
}

void speaker_off() {
    outb(0x61, inb(0x61) & 0xFC);
}

void beep(unsigned int frequency, unsigned int hundredths) {
    if (!sound_enabled) {
        return;
    }
    speaker_off_at = ticks + hundredths;
    speaker_tone(frequency);
}

void wait_ticks(unsigned int hundredths) {
    if (co_current >= 0) {
        co_sleep(hundredths);
        return;
    }
    unsigned int start = ticks;
    while (ticks - start < hundredths) {
        if (gfx_text_active) {
            gfx_text_pump();
        }
        asm volatile ("hlt");
    }
}

const unsigned int scale_notes[8] = {262, 294, 330, 349, 392, 440, 494, 523};

struct Task {
    unsigned int esp;
    bool used;
    unsigned int* stack;
    char name[16];
    int cell_first;
    int cell_last;
    volatile unsigned short* screen;
};

Task tasks[4];
int current_task = 0;

unsigned int schedule(unsigned int esp) {
    tasks[current_task].esp = esp;
    int next = current_task;
    for (int i = 0; i < 4; i++) {
        next = (next + 1) % 4;
        if (tasks[next].used) {
            break;
        }
    }
    current_task = next;
    return tasks[next].esp;
}

extern "C" void timer_stub();
extern "C" void sbx_crash(const char* why, unsigned int eip, unsigned int addr);   // gfx_sandbox.cpp
extern volatile bool g_sbx_active;
extern volatile unsigned int g_sbx_cpu, g_sbx_cpu_limit;

int theme = 0;
int pointer_speed = 1;
char os_name[16] = "XIE";
const int NUM_THEMES = 6;
const char* theme_names[NUM_THEMES] = {"Teal", "Green", "Amber", "Midnight", "Crimson", "Violet"};
const unsigned char theme_desk[NUM_THEMES]  = {0x37, 0x27, 0x67, 0x07, 0x47, 0x57};
const unsigned char theme_title[NUM_THEMES] = {0x1f, 0x2f, 0x6f, 0x5f, 0x4f, 0x5f};
const unsigned char theme_bar[NUM_THEMES]   = {0x70, 0x70, 0x70, 0x70, 0x70, 0x70};
const unsigned char theme_icon[NUM_THEMES]  = {0x70, 0x70, 0x70, 0x70, 0x70, 0x70};
const unsigned char theme_sel[NUM_THEMES]   = {0x2f, 0x1f, 0x4f, 0x3f, 0x1f, 0x2f};

int clock_row = 0;

void draw_clock() {
    volatile unsigned short* screen = text_buf;
    unsigned int seconds = ticks / 100;
    unsigned int minutes = (seconds / 60) % 100;
    seconds = seconds % 60;
    unsigned short clock_color = (clock_row == 24 ? 0x70 : theme_title[theme]) << 8;
    int base = clock_row * 80 + 75;

    screen[base + 0] = clock_color | ('0' + minutes / 10);
    screen[base + 1] = clock_color | ('0' + minutes % 10);
    screen[base + 2] = clock_color | ':';
    screen[base + 3] = clock_color | ('0' + seconds / 10);
    screen[base + 4] = clock_color | ('0' + seconds % 10);
}

extern "C" unsigned int timer_handler(unsigned int esp) {
    ticks++;
    usb_tick();                         // USB keyboard / mouse reports (does nothing without a USB controller)
    if (ticks % 100 == 0) {
        draw_clock();
    }
    if (speaker_off_at != 0 && ticks >= speaker_off_at) {
        speaker_off();
        speaker_off_at = 0;
    }
    outb(0x20, 0x20);
    // Watchdog for the browser renderer: count the ticks in which the CPU was running ring 3 code (CS has RPL 3). Too many = it is stuck
    // in a loop (a hostile page can try that): stop it. Time spent in the kernel on its behalf (downloads) does not count.
    if (g_sbx_active && (*(unsigned int*)(esp + 36) & 3) == 3) {
        if (++g_sbx_cpu > g_sbx_cpu_limit) sbx_crash("ran too long (watchdog)", *(unsigned int*)(esp + 32), 0);
    }
    return schedule(esp);
}

void set_idt_entry(int number, unsigned int handler) {
    idt[number].offset_low = handler & 0xFFFF;
    idt[number].selector = 0x08;
    idt[number].zero = 0;
    idt[number].type_attr = 0x8E;
    idt[number].offset_high = (handler >> 16) & 0xFFFF;
}

void remap_pic() {
    outb(0x20, 0x11);
    outb(0xA0, 0x11);
    outb(0x21, 0x20);
    outb(0xA1, 0x28);
    outb(0x21, 0x04);
    outb(0xA1, 0x02);
    outb(0x21, 0x01);
    outb(0xA1, 0x01);
    outb(0x21, 0xF8);
    outb(0xA1, 0xEF);
}

void init_timer() {
    unsigned int divisor = 1193182 / 100;
    outb(0x43, 0x36);
    outb(0x40, divisor & 0xFF);
    outb(0x40, (divisor >> 8) & 0xFF);
}

void init_interrupts() {
    set_idt_entry(0x21, (__UINTPTR_TYPE__)keyboard_stub);
    set_idt_entry(0x20, (__UINTPTR_TYPE__)timer_stub);
    set_idt_entry(0x2C, (__UINTPTR_TYPE__)mouse_stub);
    set_idt_entry(0x27, (__UINTPTR_TYPE__)spurious7_stub);      // spurious interrupts are harmless: ignore them instead of showing a STOP screen
    set_idt_entry(0x2F, (__UINTPTR_TYPE__)spurious15_stub);
    init_timer();
    idt_pointer.limit = sizeof(idt) - 1;
    idt_pointer.base = (__UINTPTR_TYPE__)idt;
    remap_pic();
    mouse_init();
    for (int fl = 0; fl < 64 && (inb(0x64) & 1) && inb(0x64) != 0xFF; fl++) {
        inb(0x60);
    }
    asm volatile ("lidt %0" : : "m"(idt_pointer));
    asm volatile ("sti");
}

volatile bool wake_on_second = false;
volatile unsigned int wake_every_ticks = 100;
volatile unsigned int wake_last = 0;

char read_key_raw() {
    while (true) {
        if (gfx_text_active) {
            gfx_text_pump();
        }
        asm volatile ("cli");
        if (key_head == key_tail) {
            if (mouse_listening) {
                if (mouse_clicked) {
                    mouse_clicked = false;
                    asm volatile ("sti");
                    return 5;
                }
                if (mouse_released) {
                    mouse_released = false;
                    asm volatile ("sti");
                    return 20;
                }
                if (mouse_moved) {
                    mouse_moved = false;
                    asm volatile ("sti");
                    return 6;
                }
            }
            if (wake_on_second && ticks / wake_every_ticks != wake_last) {
                wake_last = ticks / wake_every_ticks;
                asm volatile ("sti");
                return 7;
            }
            asm volatile ("sti; hlt");
            continue;
        }
        unsigned char scancode = key_buffer[key_tail];
        key_tail = (key_tail + 1) % 64;
        asm volatile ("sti");

        if (scancode == 0xE0) {
            extended = true;
        } else if (extended) {
            extended = false;
            if (scancode == 0x1D) { ctrl_held = true; }
            if (scancode == 0x9D) { ctrl_held = false; }
            if (alt_held && (scancode == 0x48 || scancode == 0x50 || scancode == 0x4B || scancode == 0x4D)) {     // Alt+arrows move the pointer (add Ctrl for big steps)
                int st = ctrl_held ? 80 : 16;
                pointer_nudge(scancode == 0x4B ? -st : (scancode == 0x4D ? st : 0), scancode == 0x48 ? -st : (scancode == 0x50 ? st : 0));
                continue;
            }
            if (scancode == 0x48) {
                return 1;
            }
            if (scancode == 0x50) {
                return 2;
            }
            if (scancode == 0x4B) {
                return 3;
            }
            if (scancode == 0x4D) {
                return 4;
            }
            if (scancode == 0x47) {
                return 14;
            }
            if (scancode == 0x4F) {
                return 15;
            }
            if (scancode == 0x53) {
                return 16;
            }
            if (scancode == 0x49) {
                return 17;
            }
            if (scancode == 0x51) {
                return 18;
            }
            if (scancode == 0x37) {     // Print Screen (its E0 2A part is ignored above)
                return 19;
            }
        } else if (scancode == 0x2A || scancode == 0x36) {
            shift_held = true;
        } else if (scancode == 0xAA || scancode == 0xB6) {
            shift_held = false;
        } else if (scancode == 0x1D) {
            ctrl_held = true;
        } else if (scancode == 0x9D) {
            ctrl_held = false;
        } else if (scancode == 0x38) {
            alt_held = true;
        } else if (scancode == 0xB8) {
            alt_held = false;
        } else if (scancode == 0x1C && alt_held) {          // Alt+Enter = click at the pointer
            mouse_apply(0, 0, true);
            mouse_apply(0, 0, false);
        } else if (scancode == 0x14 && alt_held && ctrl_held) {
            return 21;                          // Ctrl+Alt+T: open the Terminal
        } else if (scancode == 0x32 && alt_held && ctrl_held) {
            return 22;                          // Ctrl+Alt+M: open or close the XIE menu
        } else if (scancode == 0x3E && alt_held) {
            return 23;                          // Alt+F4: close the front window
        } else if (scancode == 0x0F && alt_held) {
            gwin_cycle();                       // Alt+Tab; 7 = "wake up and repaint"
            return 7;
        } else if (scancode == 0x01) {
            return 27;
        } else if (scancode < 58) {
            char c = shift_held ? keymap_shift[scancode] : keymap[scancode];
            if (c != 0) {
                return c;
            }
        }
    }
}

// Used by every app and by the desktop. Inside a text-app window (co_current >= 0) the key comes from the
// window's own event queue and the app yields to the desktop while it waits. Everywhere else it is the old blocking read.
char read_key() {
    if (co_current >= 0) {
        return (char)co_read_key();
    }
    return read_key_raw();
}

char poll_key() {
    if (co_current >= 0) {
        return (char)co_poll_key();
    }
    asm volatile ("cli");
    if (key_head == key_tail) {
        asm volatile ("sti");
        return 0;
    }
    unsigned char scancode = key_buffer[key_tail];
    key_tail = (key_tail + 1) % 64;
    asm volatile ("sti");

    if (scancode == 0xE0) {
        extended = true;
        return 0;
    }
    if (extended) {
        extended = false;
        if (scancode == 0x1D) { ctrl_held = true; return 0; }
        if (scancode == 0x9D) { ctrl_held = false; return 0; }
        if (scancode == 0x48) {
            return 1;
        }
        if (scancode == 0x50) {
            return 2;
        }
        if (scancode == 0x4B) {
            return 3;
        }
        if (scancode == 0x4D) {
            return 4;
        }
        if (scancode == 0x47) {
            return 14;
        }
        if (scancode == 0x4F) {
            return 15;
        }
        if (scancode == 0x53) {
            return 16;
        }
        if (scancode == 0x49) {
            return 17;
        }
        if (scancode == 0x51) {
            return 18;
        }
        if (scancode == 0x37) {         // Print Screen (it also sends E0 2A first, which is ignored above)
            return 19;
        }
        return 0;
    }
    if (scancode == 0x2A || scancode == 0x36) {
        shift_held = true;
        return 0;
    }
    if (scancode == 0xAA || scancode == 0xB6) {
        shift_held = false;
        return 0;
    }
    if (scancode == 0x1D) { ctrl_held = true; return 0; }
    if (scancode == 0x9D) { ctrl_held = false; return 0; }
    if (scancode == 0x38) { alt_held = true; return 0; }
    if (scancode == 0xB8) { alt_held = false; return 0; }
    if (scancode == 0x0F && alt_held) { gwin_cycle(); return 0; }       // Alt+Tab: bring the next window to the front
    if (scancode == 0x01) {
        return 27;
    }
    if (scancode < 58) {
        return shift_held ? keymap_shift[scancode] : keymap[scancode];
    }
    return 0;
}

bool str_equal(const char* a, const char* b) {
    int i = 0;
    while (a[i] != 0 && b[i] != 0) {
        if (a[i] != b[i]) {
            return false;
        }
        i++;
    }
    return a[i] == b[i];
}

bool starts_with(const char* text, const char* prefix) {
    int i = 0;
    while (prefix[i] != 0) {
        if (text[i] != prefix[i]) {
            return false;
        }
        i++;
    }
    return true;
}

void print_number(Terminal& term, unsigned int number) {
    if (number == 0) {
        term.put_char('0');
        return;
    }
    char digits[10];
    int count = 0;
    while (number > 0) {
        digits[count] = '0' + (number % 10);
        count++;
        number = number / 10;
    }
    while (count > 0) {
        count--;
        term.put_char(digits[count]);
    }
}

struct Block {
    unsigned int size;
    unsigned int free;
    Block* next;
    unsigned int magic;
};

unsigned int heap_start = 0x500000;
unsigned int heap_end = 0x2000000;
Block* heap_first = 0;
void* slots[8];

void init_heap() {
    heap_first = (Block*)heap_start;
    heap_first->size = heap_end - heap_start - sizeof(Block);
    heap_first->free = 1;
    heap_first->next = 0;
    heap_first->magic = 0xB10CB10C;
    for (int i = 0; i < 8; i++) {
        slots[i] = 0;
    }
}

void* kmalloc(unsigned int size) {
    size = (size + 7) & ~7u;
    Block* current = heap_first;
    while (current != 0) {
        if (current->free && current->size >= size) {
            if (current->size >= size + sizeof(Block) + 8) {
                Block* rest = (Block*)((__UINTPTR_TYPE__)current + sizeof(Block) + size);
                rest->size = current->size - size - sizeof(Block);
                rest->free = 1;
                rest->next = current->next;
                rest->magic = 0xB10CB10C;
                current->size = size;
                current->next = rest;
            }
            current->free = 0;
            return (void*)((__UINTPTR_TYPE__)current + sizeof(Block));
        }
        current = current->next;
    }
    return 0;
}

void kfree(void* pointer) {
    if (pointer == 0) {
        return;
    }
    Block* block = (Block*)((__UINTPTR_TYPE__)pointer - sizeof(Block));
    if (block->magic != 0xB10CB10C) {
        return;
    }
    block->free = 1;

    Block* current = heap_first;
    while (current != 0) {
        if (current->free && current->next != 0 && current->next->free) {
            current->size = current->size + sizeof(Block) + current->next->size;
            current->next = current->next->next;
        } else {
            current = current->next;
        }
    }
}

char history[8][80];
int history_count = 0;
int history_pos = 0;

void copy_text(char* destination, const char* source) {
    int i = 0;
    while (source[i] != 0 && i < 79) {
        destination[i] = source[i];
        i++;
    }
    destination[i] = 0;
}

void save_history(const char* command) {
    if (command[0] == 0) {
        return;
    }
    if (history_count > 0 && str_equal(history[history_count - 1], command)) {
        return;
    }
    if (history_count == 8) {
        for (int i = 1; i < 8; i++) {
            copy_text(history[i - 1], history[i]);
        }
        history_count = 7;
    }
    copy_text(history[history_count], command);
    history_count++;
}

void replace_line(Terminal& term, char* buffer, int& length, const char* text) {
    while (length > 0) {
        term.put_char('\b');
        length--;
    }
    int i = 0;
    while (text[i] != 0 && i < 78) {
        buffer[i] = text[i];
        term.put_char(text[i]);
        i++;
    }
    length = i;
}

bool parse_int(const char* text, int& position, int& result) {
    while (text[position] == ' ') {
        position++;
    }
    bool negative = false;
    if (text[position] == '-') {
        negative = true;
        position++;
    }
    if (text[position] < '0' || text[position] > '9') {
        return false;
    }
    int value = 0;
    while (text[position] >= '0' && text[position] <= '9') {
        value = value * 10 + (text[position] - '0');
        position++;
    }
    result = negative ? -value : value;
    return true;
}

void print_signed(Terminal& term, int number) {
    if (number < 0) {
        term.put_char('-');
        print_number(term, (unsigned int)(-number));
    } else {
        print_number(term, (unsigned int)number);
    }
}

void run_calc(Terminal& term, const char* text) {
    int position = 0;
    int a = 0;
    int b = 0;

    if (!parse_int(text, position, a)) {
        term.print("Usage: calc 5 + 3   (operators: + - * /)\n");
        return;
    }

    while (text[position] == ' ') {
        position++;
    }
    char op = text[position];
    if (op != '+' && op != '-' && op != '*' && op != '/') {
        term.print("Usage: calc 5 + 3   (operators: + - * /)\n");
        return;
    }
    position++;

    if (!parse_int(text, position, b)) {
        term.print("Usage: calc 5 + 3   (operators: + - * /)\n");
        return;
    }

    int result = 0;
    if (op == '+') {
        result = a + b;
    } else if (op == '-') {
        result = a - b;
    } else if (op == '*') {
        result = a * b;
    } else {
        if (b == 0) {
            term.print("Cannot divide by zero.\n");
            return;
        }
        result = a / b;
    }

    term.print("= ");
    print_signed(term, result);
    term.print("\n");
}

struct File {
    char name[16];
    char* data;
    unsigned int size;
    bool used;
};

File files[16];

void init_files() {
    for (int i = 0; i < 16; i++) {
        files[i].used = false;
        files[i].data = 0;
        files[i].size = 0;
        files[i].name[0] = 0;
    }
}

int find_file(const char* name) {
    for (int i = 0; i < 16; i++) {
        if (files[i].used && str_equal(files[i].name, name)) {
            return i;
        }
    }
    return -1;
}

int create_file(const char* name) {
    for (int i = 0; i < 16; i++) {
        if (!files[i].used) {
            files[i].used = true;
            files[i].data = 0;
            files[i].size = 0;
            int j = 0;
            while (name[j] != 0 && j < 15) {
                files[i].name[j] = name[j];
                j++;
            }
            files[i].name[j] = 0;
            return i;
        }
    }
    return -1;
}

bool valid_name(const char* name) {
    int length = 0;
    while (name[length] != 0) {
        if (name[length] == ' ') {
            return false;
        }
        length++;
        if (length > 15) {
            return false;
        }
    }
    return length > 0;
}

unsigned int text_length(const char* text) {
    unsigned int length = 0;
    while (text[length] != 0) {
        length++;
    }
    return length;
}

const unsigned int FILE_MAX = 16383;
const unsigned int SECTORS_PER_FILE = 32;
const unsigned int SETTINGS_SECTOR = 1;
const unsigned int FILES_START = 2;
const unsigned int DISK_MAGIC = 0x32534658;

struct DiskEntry {
    char name[16];
    unsigned int size;
    unsigned int used;
};

struct DiskHeader {
    unsigned int magic;
    DiskEntry entries[16];
};

bool disk_present = false;
bool g_disk_nvme = false;              // the system disk is the XIE partition on an NVMe SSD
bool g_disk_ahci = false;              // the system disk is the XIE partition on a SATA disk
bool g_disk_usb = false;               // the system disk is the XIE partition on a USB stick (no ATA disk found)
unsigned int sector_words[128];

bool ata_wait_ready() {
    for (int i = 0; i < 100000; i++) {
        unsigned char status = inb(0x1F7);
        if (status == 0xFF) {
            return false;
        }
        if (!(status & 0x80)) {
            return true;
        }
    }
    return false;
}

bool ata_wait_data() {
    for (int i = 0; i < 100000; i++) {
        unsigned char status = inb(0x1F7);
        if (status & 0x01) {
            return false;
        }
        if (status & 0x20) {
            return false;
        }
        if (!(status & 0x80) && (status & 0x08)) {
            return true;
        }
    }
    return false;
}

bool ata_setup(unsigned int lba) {
    if (!ata_wait_ready()) {
        return false;
    }
    outb(0x1F6, 0xF0 | ((lba >> 24) & 0x0F));
    for (int i = 0; i < 4; i++) {
        inb(0x3F6);
    }
    if (!ata_wait_ready()) {
        return false;
    }
    outb(0x1F2, 1);
    outb(0x1F3, lba & 0xFF);
    outb(0x1F4, (lba >> 8) & 0xFF);
    outb(0x1F5, (lba >> 16) & 0xFF);
    return true;
}

bool disk_read_sector(unsigned int lba, unsigned short* buffer) {
    if (g_disk_usb) return usb_sys_read(lba, buffer);
    if (g_disk_ahci) return ahci_sys_read(lba, buffer);
    if (g_disk_nvme) return nvme_sys_read(lba, buffer);
    if (!ata_setup(lba)) {
        return false;
    }
    outb(0x1F7, 0x20);
    if (!ata_wait_data()) {
        return false;
    }
    for (int i = 0; i < 256; i++) {
        buffer[i] = inw(0x1F0);
    }
    return true;
}

bool disk_write_sector(unsigned int lba, unsigned short* buffer) {
    if (g_disk_usb) return usb_sys_write(lba, buffer);
    if (g_disk_ahci) return ahci_sys_write(lba, buffer);
    if (g_disk_nvme) return nvme_sys_write(lba, buffer);
    if (!ata_setup(lba)) {
        return false;
    }
    outb(0x1F7, 0x30);
    if (!ata_wait_data()) {
        return false;
    }
    for (int i = 0; i < 256; i++) {
        outw(0x1F0, buffer[i]);
    }
    outb(0x1F7, 0xE7);
    return ata_wait_ready();
}

void disk_init() {
    outb(0x1F6, 0xF0);
    for (int i = 0; i < 4; i++) {
        inb(0x3F6);
    }
    unsigned char status = inb(0x1F7);
    disk_present = (status != 0 && status != 0xFF);
    if (!disk_present && usb_sys_present()) { disk_present = true; g_disk_usb = true; }
    if (!disk_present && ahci_sys_present()) { disk_present = true; g_disk_ahci = true; }
    if (!disk_present && nvme_sys_present()) { disk_present = true; g_disk_nvme = true; }
}

int disk_save(Terminal& term) {
    if (!disk_present) {
        term.print("No data disk found. Start QEMU with the second drive.\n");
        return -1;
    }
    for (int i = 0; i < 16; i++) {
        if (files[i].used && files[i].size > FILE_MAX) {
            term.print("File too big to save (max 16383 bytes): ");
            term.print(files[i].name);
            term.print("\n");
            return -1;
        }
    }

    unsigned char* raw = (unsigned char*)sector_words;
    for (int i = 0; i < 512; i++) {
        raw[i] = 0;
    }
    DiskHeader* header = (DiskHeader*)sector_words;
    header->magic = DISK_MAGIC;
    int count = 0;
    for (int i = 0; i < 16; i++) {
        header->entries[i].used = files[i].used ? 1 : 0;
        header->entries[i].size = files[i].size;
        for (int j = 0; j < 16; j++) {
            header->entries[i].name[j] = files[i].name[j];
        }
        if (files[i].used) {
            count++;
        }
    }
    if (!disk_write_sector(0, (unsigned short*)sector_words)) {
        term.print("Disk write failed.\n");
        return -1;
    }

    for (int i = 0; i < 16; i++) {
        if (!files[i].used || files[i].size == 0) {
            continue;
        }
        unsigned int sectors = (files[i].size + 511) / 512;
        for (unsigned int s = 0; s < sectors; s++) {
            for (unsigned int k = 0; k < 512; k++) {
                unsigned int index = s * 512 + k;
                if (index < files[i].size) {
                    raw[k] = files[i].data[index];
                } else {
                    raw[k] = 0;
                }
            }
            if (!disk_write_sector(FILES_START + i * SECTORS_PER_FILE + s, (unsigned short*)sector_words)) {
                term.print("Disk write failed.\n");
                return -1;
            }
        }
    }
    return count;
}

int disk_load() {
    if (!disk_present) {
        return -1;
    }
    if (!disk_read_sector(0, (unsigned short*)sector_words)) {
        return -1;
    }
    DiskHeader* header = (DiskHeader*)sector_words;
    if (header->magic != DISK_MAGIC) {
        return 0;
    }

    unsigned int sizes[16];
    unsigned int used[16];
    char names[16][16];
    for (int i = 0; i < 16; i++) {
        sizes[i] = header->entries[i].size;
        used[i] = header->entries[i].used;
        for (int j = 0; j < 16; j++) {
            names[i][j] = header->entries[i].name[j];
        }
        names[i][15] = 0;
    }

    for (int i = 0; i < 16; i++) {
        if (files[i].used && files[i].data != 0) {
            kfree(files[i].data);
        }
        files[i].used = false;
        files[i].data = 0;
        files[i].size = 0;
        files[i].name[0] = 0;
    }

    unsigned char* raw = (unsigned char*)sector_words;
    int loaded = 0;
    for (int i = 0; i < 16; i++) {
        if (!used[i] || sizes[i] > FILE_MAX) {
            continue;
        }
        files[i].used = true;
        for (int j = 0; j < 16; j++) {
            files[i].name[j] = names[i][j];
        }
        files[i].size = sizes[i];
        files[i].data = 0;

        if (sizes[i] > 0) {
            char* data = (char*)kmalloc(sizes[i] + 1);
            if (data == 0) {
                files[i].used = false;
                files[i].size = 0;
                return -1;
            }
            unsigned int sectors = (sizes[i] + 511) / 512;
            for (unsigned int s = 0; s < sectors; s++) {
                if (!disk_read_sector(FILES_START + i * SECTORS_PER_FILE + s, (unsigned short*)sector_words)) {
                    kfree(data);
                    files[i].used = false;
                    files[i].size = 0;
                    return -1;
                }
                for (unsigned int k = 0; k < 512; k++) {
                    unsigned int index = s * 512 + k;
                    if (index < sizes[i]) {
                        data[index] = raw[k];
                    }
                }
            }
            data[sizes[i]] = 0;
            files[i].data = data;
        }
        loaded++;
    }
    return loaded;
}

const unsigned int SETTINGS_MAGIC = 0x31544553;
const int pointer_num[3] = {1, 1, 2};
const int pointer_den[3] = {2, 1, 1};
const char* speed_label[3] = {"Slow", "Normal", "Fast"};

struct SettingsRecord {
    unsigned int magic;
    unsigned int theme;
    unsigned int sound;
    unsigned int speed;
    char name[16];
};

void apply_pointer_speed() {
    asm volatile ("cli");
    mouse_gain_num = pointer_num[pointer_speed];
    mouse_gain_den = pointer_den[pointer_speed];
    mouse_frac_x = 0;
    mouse_frac_y = 0;
    asm volatile ("sti");
}

bool settings_save() {
    if (!disk_present) {
        return false;
    }
    unsigned char* raw = (unsigned char*)sector_words;
    for (int i = 0; i < 512; i++) {
        raw[i] = 0;
    }
    SettingsRecord* rec = (SettingsRecord*)sector_words;
    rec->magic = SETTINGS_MAGIC;
    rec->theme = theme;
    rec->sound = sound_enabled ? 1 : 0;
    rec->speed = pointer_speed;
    for (int j = 0; j < 16; j++) {
        rec->name[j] = os_name[j];
    }
    return disk_write_sector(SETTINGS_SECTOR, (unsigned short*)sector_words);
}

bool settings_load() {
    if (!disk_present) {
        return false;
    }
    if (!disk_read_sector(SETTINGS_SECTOR, (unsigned short*)sector_words)) {
        return false;
    }
    SettingsRecord* rec = (SettingsRecord*)sector_words;
    if (rec->magic != SETTINGS_MAGIC) {
        return false;
    }
    if (rec->theme < (unsigned int)NUM_THEMES) {
        theme = rec->theme;
    }
    sound_enabled = (rec->sound != 0);
    if (rec->speed < 3) {
        pointer_speed = rec->speed;
    }
    if (rec->name[0] != 0) {
        for (int j = 0; j < 15; j++) {
            os_name[j] = rec->name[j];
        }
        os_name[15] = 0;
    }
    apply_pointer_speed();
    return true;
}

void settings_adjust(int item, int dir) {
    if (item == 0) {
        theme = (theme + dir + NUM_THEMES) % NUM_THEMES;
    } else if (item == 2) {
        sound_enabled = !sound_enabled;
        if (!sound_enabled) {
            speaker_off();
        }
    } else if (item == 3) {
        pointer_speed = (pointer_speed + dir + 3) % 3;
        apply_pointer_speed();
    }
    if (disk_present) {
        settings_save();
    }
    beep(900, 2);
}

void run_write(Terminal& term, const char* args) {
    char name[16];
    int i = 0;
    while (args[i] != 0 && args[i] != ' ' && i < 15) {
        name[i] = args[i];
        i++;
    }
    name[i] = 0;

    if (i == 0 || args[i] != ' ' || args[i + 1] == 0) {
        term.print("Usage: write notes hello there   (name up to 15 characters)\n");
        return;
    }

    const char* text = args + i + 1;
    int slot = find_file(name);
    if (slot == -1) {
        slot = create_file(name);
        if (slot == -1) {
            term.print("No free file slots (max 16).\n");
            return;
        }
    }

    unsigned int length = text_length(text);
    char* data = (char*)kmalloc(length + 1);
    if (data == 0) {
        term.print("Out of memory!\n");
        return;
    }
    for (unsigned int k = 0; k <= length; k++) {
        data[k] = text[k];
    }
    if (files[slot].data != 0) {
        kfree(files[slot].data);
    }
    files[slot].data = data;
    files[slot].size = length;

    term.print("Wrote ");
    print_number(term, length);
    term.print(" bytes to ");
    term.print(name);
    term.print("\n");
}

void run_append(Terminal& term, const char* args) {
    char name[16];
    int i = 0;
    while (args[i] != 0 && args[i] != ' ' && i < 15) {
        name[i] = args[i];
        i++;
    }
    name[i] = 0;

    if (i == 0 || args[i] != ' ' || args[i + 1] == 0) {
        term.print("Usage: append notes more text\n");
        return;
    }

    int slot = find_file(name);
    if (slot == -1) {
        term.print("No such file. Create it first with touch.\n");
        return;
    }

    const char* text = args + i + 1;
    unsigned int add_length = text_length(text);
    unsigned int old_length = files[slot].size;

    if (old_length + add_length > FILE_MAX) {
        term.print("That would make the file too big (max 16383 bytes).\n");
        return;
    }

    char* data = (char*)kmalloc(old_length + add_length + 1);
    if (data == 0) {
        term.print("Out of memory!\n");
        return;
    }

    for (unsigned int k = 0; k < old_length; k++) {
        data[k] = files[slot].data[k];
    }
    for (unsigned int k = 0; k <= add_length; k++) {
        data[old_length + k] = text[k];
    }

    if (files[slot].data != 0) {
        kfree(files[slot].data);
    }
    files[slot].data = data;
    files[slot].size = old_length + add_length;

    term.print("Appended ");
    print_number(term, add_length);
    term.print(" bytes to ");
    term.print(name);
    term.print(" (total ");
    print_number(term, files[slot].size);
    term.print(")\n");
}

const unsigned int EDIT_MAX = FILE_MAX;
char* edit_buffer = 0;

void ed_put(Terminal& term, int row, int col, unsigned char ch, unsigned char color) {
    term.screen[row * 80 + col] = (color << 8) | ch;
}

void ed_text(Terminal& term, int row, int col, const char* text, unsigned char color) {
    for (int i = 0; text[i] != 0 && col + i < 80; i++) {
        ed_put(term, row, col + i, (unsigned char)text[i], color);
    }
}

void ed_fill(Terminal& term, int row, int height, unsigned char color) {
    for (int r = 0; r < height; r++) {
        for (int c = 0; c < 80; c++) {
            ed_put(term, row + r, c, ' ', color);
        }
    }
}

int ed_number(Terminal& term, int row, int col, unsigned int number, unsigned char color) {
    char digits[10];
    int count = 0;
    if (number == 0) {
        digits[0] = '0';
        count = 1;
    }
    while (number > 0) {
        digits[count] = '0' + (number % 10);
        count++;
        number = number / 10;
    }
    for (int i = count - 1; i >= 0; i--) {
        ed_put(term, row, col, digits[i], color);
        col++;
    }
    return col;
}

void editor_position(const char* text, unsigned int upto, int& row, int& col) {
    row = 0;
    col = 0;
    for (unsigned int i = 0; i < upto; i++) {
        if (text[i] == '\n') {
            row++;
            col = 0;
        } else {
            col++;
            if (col == 80) {
                col = 0;
                row++;
            }
        }
    }
}

int editor_index_at(const char* text, unsigned int length, int target_row, int target_col) {
    int row = 0;
    int col = 0;
    int best = -1;
    for (unsigned int i = 0; i <= length; i++) {
        if (row == target_row && col <= target_col) {
            best = i;
        }
        if (i == length || row > target_row) {
            break;
        }
        if (text[i] == '\n') {
            row++;
            col = 0;
        } else {
            col++;
            if (col == 80) {
                col = 0;
                row++;
            }
        }
    }
    return best;
}

void editor_draw(Terminal& term, const char* name, unsigned int length, int top, int cursor_row, int cursor_col) {
    ed_fill(term, 0, 1, 0x1f);
    ed_text(term, 0, 1, "EDIT ", 0x1f);
    ed_text(term, 0, 6, name, 0x1f);

    ed_fill(term, 1, 23, 0x0f);
    int row = 0;
    int col = 0;
    for (unsigned int i = 0; i < length; i++) {
        if (row >= top + 23) {
            break;
        }
        char c = edit_buffer[i];
        if (c == '\n') {
            row++;
            col = 0;
        } else {
            if (row >= top) {
                ed_put(term, 1 + row - top, col, (unsigned char)c, 0x0f);
            }
            col++;
            if (col == 80) {
                col = 0;
                row++;
            }
        }
    }

    ed_fill(term, 24, 1, 0x70);
    int pos = 1;
    ed_text(term, 24, pos, "Ln ", 0x70);
    pos = pos + 3;
    pos = ed_number(term, 24, pos, cursor_row + 1, 0x70);
    ed_text(term, 24, pos, "  Col ", 0x70);
    pos = pos + 6;
    pos = ed_number(term, 24, pos, cursor_col + 1, 0x70);
    ed_text(term, 24, pos, "  Size ", 0x70);
    pos = pos + 7;
    pos = ed_number(term, 24, pos, length, 0x70);
    ed_text(term, 24, pos, "/16383  Home End PgUp PgDn Del  Esc: save and exit", 0x70);
}

void run_edit(Terminal& term, const char* name) {
    if (!valid_name(name)) {
        term.print("Usage: edit notes   (name up to 15 characters, no spaces)\n");
        return;
    }

    int slot = find_file(name);
    if (slot == -1) {
        slot = create_file(name);
        if (slot == -1) {
            term.print("No free file slots (max 16).\n");
            return;
        }
    }
    if (files[slot].size > EDIT_MAX) {
        term.print("File is too big to edit (max 16383 characters).\n");
        return;
    }

    edit_buffer = (char*)kmalloc(EDIT_MAX + 2);
    if (edit_buffer == 0) {
        term.print("Out of memory!\n");
        return;
    }

    unsigned int length = files[slot].size;
    for (unsigned int i = 0; i < length; i++) {
        edit_buffer[i] = files[slot].data[i];
    }
    edit_buffer[length] = 0;

    unsigned int cursor = length;
    int top = 0;
    int want_col = 0;
    int cursor_row = 0;
    int cursor_col = 0;
    bool vertical_move = false;

    outb(0x3D4, 0x0A);
    outb(0x3D5, 0x0E);
    outb(0x3D4, 0x0B);
    outb(0x3D5, 0x0F);

    while (true) {
        editor_position(edit_buffer, cursor, cursor_row, cursor_col);
        if (!vertical_move) {
            want_col = cursor_col;
        }
        if (cursor_row < top) {
            top = cursor_row;
        }
        if (cursor_row > top + 22) {
            top = cursor_row - 22;
        }
        editor_draw(term, name, length, top, cursor_row, cursor_col);
        term.row = 1 + cursor_row - top;
        term.col = cursor_col;
        term.update_cursor();

        char c = read_key();
        vertical_move = false;

        if (c == 27) {
            break;
        } else if (c == 3) {
            if (cursor > 0) {
                cursor--;
            }
        } else if (c == 4) {
            if (cursor < length) {
                cursor++;
            }
        } else if (c == 1) {
            int target = editor_index_at(edit_buffer, length, cursor_row - 1, want_col);
            if (target != -1) {
                cursor = target;
            }
            vertical_move = true;
        } else if (c == 2) {
            int target = editor_index_at(edit_buffer, length, cursor_row + 1, want_col);
            if (target != -1) {
                cursor = target;
            }
            vertical_move = true;
        } else if (c == 14) {
            int target = editor_index_at(edit_buffer, length, cursor_row, 0);
            if (target != -1) {
                cursor = target;
            }
        } else if (c == 15) {
            int target = editor_index_at(edit_buffer, length, cursor_row, 79);
            if (target != -1) {
                cursor = target;
            }
        } else if (c == 16) {
            if (cursor < length) {
                for (unsigned int i = cursor; i < length; i++) {
                    edit_buffer[i] = edit_buffer[i + 1];
                }
                length--;
            }
        } else if (c == 17) {
            int target_row = cursor_row - 22;
            if (target_row < 0) {
                target_row = 0;
            }
            int target = editor_index_at(edit_buffer, length, target_row, want_col);
            if (target != -1) {
                cursor = target;
            }
            vertical_move = true;
        } else if (c == 18) {
            int target = editor_index_at(edit_buffer, length, cursor_row + 22, want_col);
            if (target != -1) {
                cursor = target;
            } else {
                cursor = length;
            }
            vertical_move = true;
        } else if (c == '\b') {
            if (cursor > 0) {
                for (unsigned int i = cursor - 1; i < length; i++) {
                    edit_buffer[i] = edit_buffer[i + 1];
                }
                length--;
                cursor--;
            }
        } else if (c == '\n' || (c >= 32 && c < 127)) {
            if (length < EDIT_MAX) {
                for (unsigned int i = length; i > cursor; i--) {
                    edit_buffer[i] = edit_buffer[i - 1];
                }
                edit_buffer[cursor] = c;
                length++;
                cursor++;
                edit_buffer[length] = 0;
            }
        }
    }

    char* data = (char*)kmalloc(length + 1);
    term.color = 0x0f;
    term.clear();
    if (data == 0) {
        kfree(edit_buffer);
        edit_buffer = 0;
        term.print("Out of memory! Changes not saved.\n");
        return;
    }
    for (unsigned int i = 0; i < length; i++) {
        data[i] = edit_buffer[i];
    }
    data[length] = 0;
    kfree(edit_buffer);
    edit_buffer = 0;
    if (files[slot].data != 0) {
        kfree(files[slot].data);
    }
    files[slot].data = data;
    files[slot].size = length;

    term.print("Saved ");
    print_number(term, length);
    term.print(" bytes to ");
    term.print(name);
    term.print("\n");
}

Terminal* g_term = 0;

void api_print(const char* text) {
    g_term->print(text);
}

void api_put_char(char c) {
    g_term->put_char(c);
}

char api_read_key() {
    return read_key();
}

void api_print_number(unsigned int number) {
    print_number(*g_term, number);
}

unsigned int api_get_ticks() {
    if (co_current >= 0) {
        co_idle();
    }
    return ticks;
}

void api_set_color(unsigned char color) {
    g_term->color = color;
}

const char* program_names[6] = {"hello", "countdown", "guess", "evil", 0, 0};

// =====================================================================================================================
// SECURITY (step 1): programs run in RING 3 (user mode). See docs/security-lesson-1.md for a line-by-line explanation.
// =====================================================================================================================
#define USER_BASE 0x400000u              // the only memory a program may touch: 0x400000 .. 0x41FFFF (128 KB: code + stack)
#define USER_END  0x420000u
#define PAGE_DIR_ADDR 0x3F8000u          // page directory, then two page tables right after it (kernel_sec.asm uses PAGE_DIR)
#define PT0_ADDR      0x3F9000u          // covers 0x000000-0x3FFFFF  (4 KB pages)
#define PT1_ADDR      0x3FA000u          // covers 0x400000-0x7FFFFF  (4 KB pages): the user window lives here

struct GdtEntry {                        // one 8-byte descriptor of the Global Descriptor Table
    unsigned short limit_low;
    unsigned short base_low;
    unsigned char base_mid;
    unsigned char access;                // present, privilege level (ring), type
    unsigned char granularity;           // high 4 bits of the limit + flags (4 KB units, 32-bit)
    unsigned char base_high;
} __attribute__((packed));

#ifdef __x86_64__
struct GdtPointer { unsigned short limit; unsigned long long base; } __attribute__((packed));
#else
struct GdtPointer { unsigned short limit; unsigned int base; } __attribute__((packed));
#endif

#ifdef __x86_64__
struct Tss {                             // the 64-bit Task State Segment (104 bytes): the CPU only uses rsp0 (called esp0 here) and iomap for us
    unsigned int link;
    unsigned long long esp0;             // the kernel stack the CPU switches to when ring 3 is interrupted (offset 4, like the 32-bit TSS)
    unsigned long long ss0;              // (unused in 64-bit mode: this slot is really "rsp1")
    unsigned long long rsp2, reserved1, ist[7], reserved2;
    unsigned short reserved3, iomap;
} __attribute__((packed));
struct alignas(4096) GdtBox { GdtEntry e[7]; };
GdtBox g_gdt_box;
#define g_gdt g_gdt_box.e
// (GDT)                                  // 0 null, 1 kernel code, 2 kernel data, 3 user code, 4 user data, 5+6 TSS (16 bytes in long mode)
#else
struct Tss {                             // Task State Segment: the CPU only uses esp0/ss0 (and iomap) for us
    unsigned int link, esp0, ss0, esp1, ss1, esp2, ss2, cr3, eip, eflags;
    unsigned int eax, ecx, edx, ebx, esp, ebp, esi, edi;
    unsigned int es, cs, ss, ds, fs, gs, ldt;
    unsigned short trap, iomap;
} __attribute__((packed));

struct alignas(4096) GdtBox { GdtEntry e[6]; };
GdtBox g_gdt_box;
#define g_gdt g_gdt_box.e
#endif
GdtPointer g_gdt_ptr;
extern "C" Tss g_tss;
Tss g_tss;

extern "C" int enter_user(unsigned int entry, unsigned int user_esp, unsigned int page_dir);
extern "C" void leave_user(int code);
extern "C" void paging_off();
extern "C" void paging_on();
extern "C" char etext[];                        // end of the kernel's code (linker symbol)
#define PAGE_DIR_K 0x3FB000u            // kernel-only page directory (always on); kernel_sec.asm knows this address
#define PT0_K      0x3FC000u
#define PAGE_DIR_SB 0x3FD000u           // page directory used while the browser renderer runs (see gfx_sandbox.cpp)
// Which page tables are in use. The asm code (kernel_sec.asm) and gfx_sandbox.cpp read these. Start: the old 4 MB-page tables.
// If the CPU has PAE + NX, build_page_tables() switches all three to the new tables (64-bit entries with the "no execute" bit).
extern "C" unsigned int g_cr3_k, g_cr3_u, g_cr3_s, g_pae_on, g_nx_on;
#ifdef __x86_64__
extern "C" void gfx_high_install(unsigned long long* pdpt);   // gfx.cpp: shows screen memory above 4 GB in a set of tables
#endif
extern "C" unsigned int g_cr3_slot[UA_SLOTS];
unsigned int g_cr3_k = PAGE_DIR_K, g_cr3_u = PAGE_DIR_ADDR, g_cr3_s = PAGE_DIR_SB, g_pae_on = 0, g_nx_on = 0;
unsigned int g_cr3_slot[UA_SLOTS];   // all 0: no app boxes (no PAE/NX)
// The PAE tables live in free memory (the heap starts at 0x500000, the user window ends at 0x420000). 13 pages of 4 KB:
#define PAE_BASE   0x440000u
#define PAE_PDPT_U (PAE_BASE + 0x0000)  // top level (4 entries) of the program tables / sandbox tables / kernel tables
#define PAE_PDPT_S (PAE_BASE + 0x1000)
#define PAE_PDPT_K (PAE_BASE + 0x2000)
#define PAE_PD0_U  (PAE_BASE + 0x3000)  // first GB (2 MB pages), one per table set
#define PAE_PD0_S  (PAE_BASE + 0x4000)
#define PAE_PD0_K  (PAE_BASE + 0x5000)
#define PAE_PD1    (PAE_BASE + 0x6000)  // 1-2 GB, 2-3 GB, 3-4 GB: the same for everybody
#define PAE_PD2    (PAE_BASE + 0x7000)
#define PAE_PD3    (PAE_BASE + 0x8000)
#define PAE_PT_A   (PAE_BASE + 0x9000)  // 0-2 MB in 4 KB pages (shared)
#define PAE_PT_B   (PAE_BASE + 0xA000)  // 2-4 MB (shared): kernel code is here
#define PAE_PT_UW  (PAE_BASE + 0xB000)  // 4-6 MB (program tables only): the user window
#define PAE_PT_SB  (PAE_BASE + 0xC000)  // 64-66 MB (sandbox tables only): start of the renderer box (its code)
#define PAE_SLOT   (PAE_BASE + 0x10000) // the ring 3 app box tables (ua.h): for each box 3 pages = top level, first GB, and 96-98 MB in 4 KB pages
#define PAE_SLOT_SZ 0x3000u
#define PAE_NX     0x80000000u          // bit 63 of an entry = bit 31 of its upper half
#ifdef __x86_64__
#define PDPTE_F 0x07u                   // long mode: the upper levels must say present + writable + user, the lowest level decides the rights
#define PAE_PML4 0x470000u              // 9 pages (3 table sets + 6 app boxes): the new top level that long mode needs
#else
#define PDPTE_F 0x01u                   // (32-bit PAE: only "present" is allowed in these 4 entries)
#endif
extern "C" void syscall_stub();
extern "C" unsigned int isr_table[32];

bool g_user_running = false;             // a ring 3 program is (supposed to be) running right now
const char* g_prog_name = "";
void* g_user_shadow = 0;                 // the text screen of the window that runs the program

static void gdt_set(int i, unsigned int base, unsigned int limit, unsigned char access, unsigned char gran) {
    g_gdt[i].limit_low = limit & 0xFFFF;
    g_gdt[i].base_low = base & 0xFFFF;
    g_gdt[i].base_mid = (base >> 16) & 0xFF;
    g_gdt[i].access = access;
    g_gdt[i].granularity = ((limit >> 16) & 0x0F) | (gran & 0xF0);
    g_gdt[i].base_high = (base >> 24) & 0xFF;
}

void idt_gate(int number, unsigned int handler, unsigned char type_attr) {
    idt[number].offset_low = handler & 0xFFFF;
    idt[number].selector = 0x08;
    idt[number].zero = 0;
    idt[number].type_attr = type_attr;
    idt[number].offset_high = (handler >> 16) & 0xFFFF;
}

// Builds the page tables (but does NOT turn paging on: that only happens while a program runs).
static void build_page_tables() {
    unsigned int* pd = (unsigned int*)PAGE_DIR_ADDR;
    unsigned int* pt0 = (unsigned int*)PT0_ADDR;
    unsigned int* pt1 = (unsigned int*)PT1_ADDR;
    for (unsigned int i = 0; i < 1024; i++) {
        pt0[i] = (i << 12) | 0x03;                       // present + writable, SUPERVISOR only
        pt1[i] = (0x400000u + (i << 12)) | 0x03;
    }
    for (unsigned int i = 0; i < (USER_END - USER_BASE) / 4096; i++) {
        pt1[i] |= 0x04;                                  // the user window: bit 2 = ring 3 may use it
    }
    pd[0] = PT0_ADDR | 0x03;
    pd[1] = PT1_ADDR | 0x07;                             // (the directory entry needs the user bit too)
    for (unsigned int i = 2; i < 1024; i++) {
        pd[i] = (i << 22) | 0x83;                        // 4 MB page, identity, present+writable+big page, supervisor only
        if (i >= 32) {
            pd[i] |= 0x18;                               // above 128 MB (screen memory, hardware): do not cache
        }
    }
    // The page directory of the browser SANDBOX (sbx.h): exactly like the kernel tables, except that the 24 MB box is user memory.
    // The normal user window (0x400000) is NOT user memory here, so the renderer cannot even see the little test programs.
    unsigned int* pds = (unsigned int*)PAGE_DIR_SB;
    pds[0] = PT0_ADDR | 0x03;
    pds[1] = 0x400000u | 0x83;
    for (unsigned int i = 2; i < 1024; i++) {
        pds[i] = (i << 22) | 0x83;
        if (i >= 32) pds[i] |= 0x18;
        if (i >= SB_PD_FIRST && i <= SB_PD_LAST) pds[i] |= 0x04;    // bit 2: ring 3 may use these six 4 MB pages
    }
    // The always-on KERNEL tables: like the above but page 0 is NOT mapped (NULL pointer = instant fault), nothing is user-accessible,
    // and the kernel's code pages are read-only.
    unsigned int* pdk = (unsigned int*)PAGE_DIR_K;
    unsigned int* ptk = (unsigned int*)PT0_K;
    unsigned int text_lo = 0x210000u, text_hi = ((__UINTPTR_TYPE__)etext) & ~0xFFFu;
    for (unsigned int i = 0; i < 1024; i++) {
        unsigned int a = i << 12;
        ptk[i] = a | 0x03;
        if (a >= text_lo && a < text_hi) ptk[i] = a | 0x01;      // present, read-only
    }
    ptk[0] = 0;                                                  // page 0 (the real-mode vector table) is not mapped
    pdk[0] = PT0_K | 0x03;
    pdk[1] = 0x400000u | 0x83;                                   // 4 MB .. 8 MB: plain supervisor page (the user window is only in the user tables)
    for (unsigned int i = 2; i < 1024; i++) {
        pdk[i] = (i << 22) | 0x83;
        if (i >= 32) pdk[i] |= 0x18;
    }
}
static void build_pae_tables();
static bool cpu_has_pae_nx();

// SMEP (Supervisor Mode Execution Prevention): once CR4 bit 20 is set, the CPU refuses to let the kernel (ring 0) run code from a
// page marked "user". Even if an attacker tricks the kernel into jumping into an app's memory, the CPU stops it. Needs CPUID.7:EBX bit 7.
int g_smep_on = 0;
static void enable_smep() {
    unsigned int a, b, c, d;
    asm volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0));
    if (a < 7 || !g_nx_on) return;
    asm volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(7), "c"(0));
    if (!(b & (1u << 7))) return;
    __UINTPTR_TYPE__ cr4;
    asm volatile ("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (__UINTPTR_TYPE__)1 << 20;
    asm volatile ("mov %0, %%cr4" : : "r"(cr4) : "memory");
    g_smep_on = 1;
}

// SMAP: the kernel may not even READ or WRITE a page marked "user" (app memory) by accident. Needs CPUID.7:EBX bit 20.
int g_smap_on = 0;
static void enable_smap() {
    unsigned int a, b, c, d;
    asm volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0));
    if (a < 7 || !g_nx_on) return;
    asm volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(7), "c"(0));
    if (!(b & (1u << 20))) return;
    __UINTPTR_TYPE__ cr4;
    asm volatile ("mov %%cr4, %0" : "=r"(cr4));
    cr4 |= (__UINTPTR_TYPE__)1 << 21;
    asm volatile ("mov %0, %%cr4" : : "r"(cr4) : "memory");
    asm volatile ("clac" : : : "cc");                      // AC flag clear: SMAP is in force
    g_smap_on = 1;
}

// Does the CPU have PAE (64-bit page table entries) and NX (the "no execute" bit)?
static bool cpu_has_pae_nx() {
    unsigned int a, b, c, d;
    asm volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0));
    if (a < 1) return false;
    asm volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1));
    if (!(d & (1u << 6))) return false;                  // CPUID.1:EDX bit 6 = PAE
    asm volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000000u));
    if (a < 0x80000001u) return false;
    asm volatile ("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000001u));
    return (d & (1u << 20)) != 0;                        // CPUID.80000001:EDX bit 20 = NX
}

// An entry is two 32-bit halves: low = address + flags (1 present, 2 writable, 4 user, 8/0x10 no cache, 0x80 big 2 MB page),
// high = bit 31 is NX. Every page is NOT executable unless a rule below says so.
static void pae_put(unsigned int* table, unsigned int index, unsigned int lo, unsigned int hi) {
    table[index * 2] = lo;
    table[index * 2 + 1] = hi;
}

bool g_ro_on = false;
// After boot the interrupt table and the segment table never change again. This makes their pages read-only, so a bug
// (or an attacker who can write somewhere in the kernel) can no longer redirect an interrupt or edit a segment.
static void lock_tables() {
    if (!g_nx_on) return;                                  // the page tables only exist when the CPU has PAE + NX
    unsigned int* ta = (unsigned int*)PAE_PT_A;            // 0-2 MB: the kernel's data (and so the two tables) lives here
    unsigned int pages[2] = { (unsigned int)(__UINTPTR_TYPE__)&g_idt_box, (unsigned int)(__UINTPTR_TYPE__)&g_gdt_box };
    for (int k = 0; k < 2; k++) {
        if (pages[k] < 0x1000u || pages[k] >= 0x200000u || (pages[k] & 0xFFFu)) return;   // not where we expect: leave everything writable
    }
    for (int k = 0; k < 2; k++) pae_put(ta, pages[k] >> 12, pages[k] | 0x01, PAE_NX);     // present, NOT writable, not executable
    __UINTPTR_TYPE__ cr3; asm volatile ("mov %%cr3, %0" : "=r"(cr3)); asm volatile ("mov %0, %%cr3" : : "r"(cr3) : "memory");
    g_ro_on = true;
}

// The first GB: entries 0 and 1 point to 4 KB page tables (low memory and the kernel), the rest are plain 2 MB pages.
static void pae_fill_pd0(unsigned int* pd) {
    pae_put(pd, 0, PAE_PT_A | 0x03, 0);
    pae_put(pd, 1, PAE_PT_B | 0x03, 0);
    for (unsigned int e = 2; e < 512; e++) {
        unsigned int a = e << 21;
        unsigned int lo = a | 0x83;                      // 2 MB page, identity, present + writable, supervisor only
        if (a >= 0x8000000u) lo |= 0x18;                 // above 128 MB (screen memory, hardware): do not cache
        pae_put(pd, e, lo, PAE_NX);
    }
}

static void build_pae_tables() {
    unsigned int* base = (unsigned int*)PAE_BASE;
    for (unsigned int i = 0; i < (0x10000u + PAE_SLOT_SZ * UA_SLOTS) / 4; i++) base[i] = 0;
    unsigned int text_lo = 0x210000u, text_hi = (((__UINTPTR_TYPE__)etext) + 0xFFFu) & ~0xFFFu;
    // 0-2 MB: page 0 stays unmapped (NULL pointer = fault). Only 0x7000 (the BIOS disk helper) may run code, and it is read-only.
    unsigned int* ta = (unsigned int*)PAE_PT_A;
    for (unsigned int i = 1; i < 512; i++) {
        unsigned int a = i << 12;
        if (a == 0x7000u) pae_put(ta, i, a | 0x01, 0);
        else pae_put(ta, i, a | 0x03, PAE_NX);
    }
    // 2-4 MB: the kernel's code is read-only + executable, everything else (data, stack, tables, programs) is NOT executable.
    unsigned int* tb = (unsigned int*)PAE_PT_B;
    for (unsigned int i = 0; i < 512; i++) {
        unsigned int a = 0x200000u + (i << 12);
        if (a >= text_lo && a < text_hi) pae_put(tb, i, a | 0x01, 0);
        else pae_put(tb, i, a | 0x03, PAE_NX);
    }
    // 4-6 MB (program tables): the first page of the user window holds the program's code: user, read-only, executable.
    // The other pages of the window (data, stack) are user, writable, NOT executable. Everything else here: supervisor only.
    unsigned int* tu = (unsigned int*)PAE_PT_UW;
    for (unsigned int i = 0; i < 512; i++) {
        unsigned int a = 0x400000u + (i << 12);
        if (i == 0) pae_put(tu, i, a | 0x05, 0);
        else if (i < (USER_END - USER_BASE) / 4096) pae_put(tu, i, a | 0x07, PAE_NX);
        else pae_put(tu, i, a | 0x03, PAE_NX);
    }
    // 64-66 MB (sandbox tables): the renderer's program code is user + read-only + executable, all its data user + writable + NOT executable.
    unsigned int* ts = (unsigned int*)PAE_PT_SB;
    unsigned int rt_hi = (SB_TEXT_END + 0xFFFu) & ~0xFFFu;
    for (unsigned int i = 0; i < 512; i++) {
        unsigned int a = SB_BASE + (i << 12);
        if (a < rt_hi) pae_put(ts, i, a | 0x05, 0);
        else pae_put(ts, i, a | 0x07, PAE_NX);
    }
    // 1 GB .. 4 GB: plain, shared by all table sets
    unsigned int* hi_pd[3] = { (unsigned int*)PAE_PD1, (unsigned int*)PAE_PD2, (unsigned int*)PAE_PD3 };
    for (unsigned int g = 0; g < 3; g++) {
        for (unsigned int e = 0; e < 512; e++) {
            unsigned int a = ((g + 1) << 30) + (e << 21);
            pae_put(hi_pd[g], e, a | 0x9B, PAE_NX);      // 2 MB page, present + writable, no cache
        }
    }
    unsigned int* pdu = (unsigned int*)PAE_PD0_U;
    unsigned int* pds = (unsigned int*)PAE_PD0_S;
    unsigned int* pdk = (unsigned int*)PAE_PD0_K;
        pae_fill_pd0(pdu); pae_fill_pd0(pds); pae_fill_pd0(pdk);
    pae_put(pdu, 2, PAE_PT_UW | 0x07, 0);                // 4-6 MB: the user window (the entry needs the user bit too)
    for (unsigned int e = SB_BASE >> 21; e < (SB_END >> 21); e++) {   // the renderer's 24 MB box: user memory in the sandbox tables
        if (e == (SB_BASE >> 21)) pae_put(pds, e, PAE_PT_SB | 0x07, 0);
        else pae_put(pds, e, (e << 21) | 0x87, PAE_NX);
    }
    // one table set for every app box: the app always sees its box at 96 MB (0x6000000), but box k really is at 96 + 4k MB.
    // The first 2 MB are 4 KB pages (the code range is set when an app starts, see uapp_map_text), the second 2 MB one plain data page.
    for (unsigned int k = 0; k < UA_SLOTS; k++) {
        unsigned int tb = PAE_SLOT + k * PAE_SLOT_SZ;
        unsigned int* pdk2 = (unsigned int*)(tb + 0x1000);
        unsigned int* ptk2 = (unsigned int*)(tb + 0x2000);
        unsigned int* tp = (unsigned int*)tb;
        pae_fill_pd0(pdk2);
        pae_put(pdk2, UA_BASE >> 21, (tb + 0x2000) | 0x07, 0);
        pae_put(pdk2, (UA_BASE >> 21) + 1, (UA_SLOT_PHYS(k) + 0x200000u) | 0x87, PAE_NX);
        for (unsigned int i = 0; i < 512; i++) pae_put(ptk2, i, (UA_SLOT_PHYS(k) + (i << 12)) | 0x07, PAE_NX);
        pae_put(tp, 0, (tb + 0x1000) | PDPTE_F, 0);
        pae_put(tp, 1, PAE_PD1 | PDPTE_F, 0);
        pae_put(tp, 2, PAE_PD2 | PDPTE_F, 0);
        pae_put(tp, 3, PAE_PD3 | PDPTE_F, 0);
        g_cr3_slot[k] = tb;
    }
    unsigned int* top[3] = { (unsigned int*)PAE_PDPT_U, (unsigned int*)PAE_PDPT_S, (unsigned int*)PAE_PDPT_K };
    unsigned int first[3] = { PAE_PD0_U, PAE_PD0_S, PAE_PD0_K };
    for (unsigned int t = 0; t < 3; t++) {
        pae_put(top[t], 0, first[t] | PDPTE_F, 0);
        pae_put(top[t], 1, PAE_PD1 | PDPTE_F, 0);
        pae_put(top[t], 2, PAE_PD2 | PDPTE_F, 0);
        pae_put(top[t], 3, PAE_PD3 | PDPTE_F, 0);
    }
#ifdef __x86_64__
    // Long mode has one more level: CR3 points to a PML4 page whose first entry points to the 4-entry table we just built.
    unsigned int roots[3 + UA_SLOTS] = { PAE_PDPT_U, PAE_PDPT_S, PAE_PDPT_K };
    for (unsigned int k = 0; k < UA_SLOTS; k++) roots[3 + k] = g_cr3_slot[k];
    unsigned int* pm = (unsigned int*)PAE_PML4;
    for (unsigned int i = 0; i < (3 + UA_SLOTS) * 1024; i++) pm[i] = 0;
    for (unsigned int t = 0; t < 3 + UA_SLOTS; t++) pae_put((unsigned int*)(PAE_PML4 + t * 0x1000), 0, roots[t] | 0x07, 0);
    g_cr3_u = PAE_PML4; g_cr3_s = PAE_PML4 + 0x1000; g_cr3_k = PAE_PML4 + 0x2000;
    for (unsigned int k = 0; k < UA_SLOTS; k++) g_cr3_slot[k] = PAE_PML4 + (3 + k) * 0x1000;
    // screen memory above 4 GB (new laptops): every table set needs the window, or the screen vanishes when these tables are loaded
    for (unsigned int t = 0; t < 3 + UA_SLOTS; t++) gfx_high_install((unsigned long long*)(__UINTPTR_TYPE__)roots[t]);
#else
    g_cr3_u = PAE_PDPT_U; g_cr3_s = PAE_PDPT_S; g_cr3_k = PAE_PDPT_K;
#endif
    g_pae_on = 1; g_nx_on = 1;
}

// Called when an app starts in box k: its program code (the first pages, up to text_end) becomes read-only + executable, everything else stays writable + NOT executable.
extern "C" void uapp_map_text(int k, unsigned int text_end, int span) {
    if (k < 0 || k >= (int)UA_SLOTS || !g_pae_on) return;
    unsigned int* ptk2 = (unsigned int*)(PAE_SLOT + (unsigned int)k * PAE_SLOT_SZ + 0x2000);
    unsigned int hi = (text_end + 0xFFFu) & ~0xFFFu;
    for (unsigned int i = 0; i < 512; i++) {
        unsigned int v = UA_BASE + (i << 12);
        if (v < hi) pae_put(ptk2, i, (UA_SLOT_PHYS(k) + (i << 12)) | 0x05, 0);
        else pae_put(ptk2, i, (UA_SLOT_PHYS(k) + (i << 12)) | 0x07, PAE_NX);
    }
    // a wide app (8 MB) also sees the next two 2 MB pieces of the following box (virtual 100-104 MB); other apps see nothing there
    unsigned int* pdk2 = (unsigned int*)(PAE_SLOT + (unsigned int)k * PAE_SLOT_SZ + 0x1000);
    for (unsigned int j = 2; j < 8; j++) {
        unsigned int e = (UA_BASE >> 21) + j;
        if ((int)j < 2 * span) pae_put(pdk2, e, (UA_SLOT_PHYS(k) + (j << 21)) | 0x87, PAE_NX);
        else pae_put(pdk2, e, (e << 21) | 0x83, PAE_NX);
    }
}

// ---- "XIE STOP" screen: instead of rebooting silently, say WHAT went wrong (so it can be fixed), then wait for a key and restart.
static void hex8(char* d, unsigned int v) { const char* h = "0123456789ABCDEF"; for (int i = 0; i < 8; i++) d[i] = h[(v >> (28 - i * 4)) & 15]; d[8] = 0; }
static void stop_screen(const char* why, unsigned int a, unsigned int b, unsigned int c) {
    asm volatile ("cli");
    if (gfx_ok) {
        char l[64]; int y = 40;
        gfx_fill(0, 0, GFX_W, GFX_HT, 0x00AA0000);
        gfx_text(40, y, "XIE STOP - the system hit a fatal error and must restart", 0xFFFFFF, -1); y += 32;
        gfx_text(40, y, why, 0xFFFF80, -1); y += 32;
        const char* nm[3] = { "EIP / caller : ", "address/error: ", "extra        : " };
        unsigned int v[3] = { a, b, c };
        for (int i = 0; i < 3; i++) { int n = 0; while (nm[i][n]) { l[n] = nm[i][n]; n++; } hex8(l + n, v[i]); gfx_text(40, y, l, 0xFFFFFF, -1); y += 20; }
        y += 16;
        gfx_text(40, y, "Please tell the developer these numbers. Press any key to restart.", 0xFFFFFF, -1);
        gfx_flip();
        for (;;) { if (inb(0x64) & 1) { inb(0x60); break; } }
    }
    reboot_now();
}

// ---- stack protector (gcc -fstack-protector-strong): a secret "canary" sits between a function's buffers and its return address.
// If a buffer overflow overwrites it, the check at the end of the function fails and we reboot instead of letting the attacker
// steer the CPU. The canary is random per boot; its lowest byte is 0 so string-copy overflows cannot copy it correctly.
extern "C" {
__UINTPTR_TYPE__ __stack_chk_guard = 0x00000AFF;           // (replaced by a random value in seed_canary() right after start-up)
void __stack_chk_fail() {
    stop_screen("Stack overflow detected (stack canary was changed)", (__UINTPTR_TYPE__)__builtin_return_address(0), 0, 0);
    for (;;) { asm volatile ("cli; hlt"); }
}
}
__attribute__((no_stack_protector)) static void seed_canary() {
    unsigned int lo, hi;
    asm volatile ("rdtsc" : "=a"(lo), "=d"(hi));         // the cycle counter adds a little extra entropy at this early point
    unsigned int t[2] = { lo, hi };
    crypto_random_add(t, sizeof(t));
    unsigned int g = 0;
    crypto_random(&g, sizeof(g));
    __stack_chk_guard = (g & 0xFFFFFF00u) | 0x00u;
}

void init_security() {
    // (the access byte's lowest bit, "accessed", is set from the start: the CPU would otherwise try to write it into the GDT, which is read-only after boot)
    // the GDT: 0 null, 1 kernel code (ring 0), 2 kernel data, 3 user code (ring 3), 4 user data, 5 TSS
    gdt_set(0, 0, 0, 0, 0);
#ifdef __x86_64__
    gdt_set(1, 0, 0xFFFFF, 0x9B, 0xAF);                  // 64-bit kernel code: the "L" flag (0x20) is set, "D" is clear
#else
    gdt_set(1, 0, 0xFFFFF, 0x9B, 0xCF);
#endif
    gdt_set(2, 0, 0xFFFFF, 0x93, 0xCF);
    gdt_set(3, 0, 0xFFFFF, 0xFB, 0xCF);
    gdt_set(4, 0, 0xFFFFF, 0xF3, 0xCF);
    unsigned char* t = (unsigned char*)&g_tss;
    for (unsigned int i = 0; i < sizeof(Tss); i++) {
        t[i] = 0;
    }
#ifndef __x86_64__
    g_tss.ss0 = 0x10;                                    // the kernel stack segment used when ring 3 is interrupted
#endif
    g_tss.esp0 = 0x3F0000;                               // (enter_user sets the real value)
    g_tss.iomap = sizeof(Tss);                           // no I/O permission bitmap: ring 3 may not use ANY port
    gdt_set(5, (__UINTPTR_TYPE__)&g_tss, sizeof(Tss) - 1, 0x89, 0x00);
    g_gdt_ptr.limit = sizeof(g_gdt) - 1;
    g_gdt_ptr.base = (__UINTPTR_TYPE__)g_gdt;
#ifdef __x86_64__
    asm volatile (                                       // 64-bit mode has no "ljmp": push the new CS and an address, then "return far"
        "lgdt %0\n"
        "pushq $0x08\n"
        "leaq 1f(%%rip), %%rax\n"
        "pushq %%rax\n"
        "lretq\n"
        "1:\n"
        "mov $0x10, %%ax\n"
        "mov %%ax, %%ds\n"
        "mov %%ax, %%es\n"
        "mov %%ax, %%fs\n"
        "mov %%ax, %%gs\n"
        "mov %%ax, %%ss\n"
        : : "m"(g_gdt_ptr) : "rax", "memory");
#else
    asm volatile (
        "lgdt %0\n"
        "ljmp $0x08, $1f\n"
        "1:\n"
        "mov $0x10, %%ax\n"
        "mov %%ax, %%ds\n"
        "mov %%ax, %%es\n"
        "mov %%ax, %%fs\n"
        "mov %%ax, %%gs\n"
        "mov %%ax, %%ss\n"
        : : "m"(g_gdt_ptr) : "ax", "memory");
#endif
    asm volatile ("ltr %%ax" : : "a"((unsigned short)0x28));
    build_page_tables();
    if (cpu_has_pae_nx()) build_pae_tables();             // NX: data can no longer be run as code
    for (int i = 0; i < 32; i++) {
        idt_gate(i, isr_table[i], 0x8E);                 // CPU exceptions: ring 0 only
    }
    idt_gate(0x80, (__UINTPTR_TYPE__)syscall_stub, 0xEE);    // 0xEE = like 0x8E but ring 3 is ALLOWED to use this door
}

static const char* const exception_names[32] = {
    "divide error", "debug", "NMI", "breakpoint", "overflow", "bound range", "invalid instruction", "no FPU",
    "double fault", "coprocessor", "bad TSS", "segment not present", "stack fault", "protection fault (privileged or illegal)",
    "page fault (forbidden memory)", "reserved", "FPU error", "alignment", "machine check", "SIMD error",
    "virtualization", "control protection", "reserved", "reserved", "reserved", "reserved", "reserved", "reserved",
    "reserved", "reserved", "security", "reserved"
};

static void print_hex(Terminal& term, unsigned int v) {
    term.print("0x");
    for (int shift = 28; shift >= 0; shift -= 4) {
        unsigned int d = (v >> shift) & 0xF;
        term.put_char(d < 10 ? '0' + d : 'a' + (d - 10));
    }
}

// Called when a ring 3 program must die (crash or misbehaviour). Reports in the terminal, then returns to run_program.
static void kill_user(const char* why, unsigned int eip, bool with_addr, unsigned int addr, unsigned int err) {
    unsigned char old_color = g_term->color;
    g_term->color = 0x0c;
    g_term->print("\nProgram crashed: ");
    g_term->print(g_prog_name);
    g_term->print(" - ");
    g_term->print(why);
    g_term->print("\n  at instruction ");
    print_hex(*g_term, eip);
    if (with_addr) {
        g_term->print(", touching address ");
        print_hex(*g_term, addr);
        g_term->print((err & 2) ? " (write)" : " (read)");
    }
    g_term->print("\nThe operating system is fine: only the program was stopped.\n");
    g_term->color = old_color;
    g_user_running = false;
    leave_user(-1);
}

// regs[0..7] = edi esi ebp esp ebx edx ecx eax (pushad), regs[8] = vector, regs[9] = error code, regs[10..12] = eip cs eflags
extern "C" void sbx_crash(const char* why, unsigned int eip, unsigned int addr);
extern "C" void sbx_syscall(unsigned int* regs);
extern volatile bool g_sbx_active;
static const char* fault_name(unsigned int vec, unsigned int err) {
    if (vec == 14 && (err & 16)) return "tried to RUN code it may not run (NX)";   // error code bit 4 = the fault was an instruction fetch
    return exception_names[vec & 31];
}

extern "C" void exception_handler(unsigned int* regs) {
    unsigned int vec = regs[8], err = regs[9], eip = regs[10], cs = regs[11];
    if ((cs & 3) == 3 && g_sbx_active) {                  // the browser renderer broke a rule: stop only the renderer
        __UINTPTR_TYPE__ cr2 = 0;
        if (vec == 14) asm volatile ("mov %%cr2, %0" : "=r"(cr2));
        sbx_crash(fault_name(vec, err), eip, cr2);
    }
    if ((cs & 3) == 3 && g_user_running) {
        __UINTPTR_TYPE__ cr2 = 0;
        if (vec == 14) {
            asm volatile ("mov %%cr2, %0" : "=r"(cr2));
        }
        kill_user(fault_name(vec, err), eip, vec == 14, cr2, err);
    }
    { __UINTPTR_TYPE__ cr2 = 0; asm volatile ("mov %%cr2, %0" : "=r"(cr2)); stop_screen(fault_name(vec, err), eip, vec == 14 ? cr2 : err, vec); }   // a fault inside the kernel itself
}

static bool user_range_ok(unsigned int p, unsigned int len) {
    return p >= USER_BASE && p < USER_END && len <= USER_END - p;
}

// int 0x80: regs[7] = eax = system call number (and the return value), regs[4] = ebx = argument
// These two programs' system calls (terminal programs and the renderer) read the program's memory on purpose, after checking
// the pointer: for the length of such a call SMAP is switched off for the kernel (AC flag), and always switched back on.
extern "C" void smap_close() { if (g_smap_on) asm volatile ("clac" : : : "cc"); }
static void syscall_handler_inner(unsigned int* regs);
extern "C" void syscall_handler(unsigned int* regs) {
    if (g_smap_on) asm volatile ("stac" : : : "cc");
    syscall_handler_inner(regs);
    smap_close();
}
static void syscall_handler_inner(unsigned int* regs) {
    if (g_sbx_active) { sbx_syscall(regs); return; }         // the renderer has its own (tiny) set of system calls
    unsigned int num = regs[7], arg = regs[4];
    if (num == 0) {                                      // exit(code)
        g_user_running = false;
        leave_user((int)arg);
    } else if (num == 1) {                               // print(string): NEVER trust the pointer a program gives us
        char buf[65];
        unsigned int total = 0;
        bool done = false;
        while (!done && total < 4096) {
            unsigned int n = 0;
            while (n < 64) {
                unsigned int addr = arg + total + n;
                if (!user_range_ok(addr, 1)) {
                    kill_user("gave the kernel a bad pointer", regs[8], true, addr, 0);
                }
                char c = *(char*)addr;
                if (c == 0) {
                    done = true;
                    break;
                }
                buf[n] = c;
                n++;
            }
            buf[n] = 0;
            g_term->print(buf);
            total += n;
        }
    } else if (num == 2) {
        g_term->put_char((char)arg);
    } else if (num == 3) {
        regs[7] = (unsigned int)(int)api_read_key();
    } else if (num == 4) {
        print_number(*g_term, arg);
    } else if (num == 5) {
        regs[7] = api_get_ticks();
    } else if (num == 6) {
        g_term->color = (unsigned char)arg;
    } else {
        regs[7] = (unsigned int)-1;                      // unknown system call
    }
}

void run_program(Terminal& term, const char* name) {
    int slot = -1;
    for (int i = 0; i < 6; i++) {
        if (program_names[i] != 0 && str_equal(program_names[i], name)) {
            slot = i;
        }
    }
    if (slot == -1) {
        term.print("No such program. Type programs to see the list.\n");
        return;
    }

    unsigned char* source = (unsigned char*)(0x3E0000 + slot * 2048);
    unsigned char* target = (unsigned char*)USER_BASE;
    for (unsigned int i = 0; i < USER_END - USER_BASE; i++) {    // wipe the program window: nothing of an earlier program stays
        target[i] = 0;
    }
    for (int i = 0; i < 2048; i++) {
        target[i] = source[i];
    }

    g_term = &term;
    g_prog_name = program_names[slot];
    g_user_shadow = (void*)text_buf;
    g_user_running = true;
    enter_user(USER_BASE, USER_END - 16, g_cr3_u); smap_close();                        // returns when the program exits or is killed
    g_user_running = false;
}

void init_tasks() {
    for (int i = 0; i < 4; i++) {
        tasks[i].used = false;
        tasks[i].stack = 0;
        tasks[i].esp = 0;
        tasks[i].name[0] = 0;
        tasks[i].cell_first = 0;
        tasks[i].cell_last = 0;
        tasks[i].screen = text_buf;
    }
    tasks[0].used = true;
    copy_text(tasks[0].name, "shell");
}

void task_exit() {
    asm volatile ("cli");
    tasks[current_task].used = false;
    asm volatile ("sti");
    while (true) {
        asm volatile ("hlt");
    }
}

void task_spin() {
    volatile unsigned short* screen = tasks[current_task].screen;
    const char frames[4] = {'|', '/', '-', '\\'};
    while (true) {
        screen[72] = 0x0e00 | frames[(ticks / 10) % 4];
    }
}

void task_count() {
    volatile unsigned short* screen = tasks[current_task].screen;
    unsigned int n = 0;
    unsigned int last = ticks;
    while (true) {
        if (ticks - last >= 50) {
            last = ticks;
            n++;
            unsigned int value = n;
            for (int i = 5; i >= 0; i--) {
                screen[64 + i] = 0x0b00 | ('0' + value % 10);
                value = value / 10;
            }
        }
    }
}

void task_blink() {
    volatile unsigned short* screen = tasks[current_task].screen;
    while (true) {
        if ((ticks / 50) % 2 == 0) {
            screen[70] = 0x2f20;
        } else {
            screen[70] = 0x4f20;
        }
    }
}

int spawn_task(const char* name, void (*function)(), int cell_first, int cell_last) {
    int slot = -1;
    for (int i = 1; i < 4; i++) {
        if (!tasks[i].used) {
            slot = i;
            break;
        }
    }
    if (slot == -1) {
        return -1;
    }

    if (tasks[slot].stack != 0) {
        kfree(tasks[slot].stack);
        tasks[slot].stack = 0;
    }
    unsigned int* stack = (unsigned int*)kmalloc(4096);
    if (stack == 0) {
        return -2;
    }

    unsigned int* top = stack + 1024;
    top--;
    *top = (__UINTPTR_TYPE__)task_exit;
    top--;
    *top = 0x202;
    top--;
    *top = 0x08;
    top--;
    *top = (__UINTPTR_TYPE__)function;
    for (int i = 0; i < 8; i++) {
        top--;
        *top = 0;
    }

    copy_text(tasks[slot].name, name);
    tasks[slot].stack = stack;
    tasks[slot].esp = (__UINTPTR_TYPE__)top;
    tasks[slot].cell_first = cell_first;
    tasks[slot].cell_last = cell_last;
    tasks[slot].screen = text_buf;

    asm volatile ("cli");
    tasks[slot].used = true;
    asm volatile ("sti");
    return slot;
}

bool kill_task(const char* name) {
    for (int i = 1; i < 4; i++) {
        if (tasks[i].used && str_equal(tasks[i].name, name)) {
            asm volatile ("cli");
            tasks[i].used = false;
            asm volatile ("sti");
            if (tasks[i].stack != 0) {
                kfree(tasks[i].stack);
                tasks[i].stack = 0;
            }
            volatile unsigned short* screen = tasks[i].screen;
            for (int c = tasks[i].cell_first; c <= tasks[i].cell_last; c++) {
                screen[c] = 0x0720;
            }
            return true;
        }
    }
    return false;
}

bool split_two(const char* args, char* first, char* second) {
    int i = 0;
    while (args[i] != 0 && args[i] != ' ' && i < 15) {
        first[i] = args[i];
        i++;
    }
    first[i] = 0;
    if (i == 0 || args[i] != ' ') {
        return false;
    }
    while (args[i] == ' ') {
        i++;
    }
    int j = 0;
    while (args[i] != 0 && args[i] != ' ' && j < 15) {
        second[j] = args[i];
        i++;
        j++;
    }
    second[j] = 0;
    while (args[i] == ' ') {
        i++;
    }
    return j > 0 && args[i] == 0;
}

bool contains_text(const char* text, const char* part) {
    for (int i = 0; text[i] != 0; i++) {
        int j = 0;
        while (part[j] != 0 && text[i + j] == part[j]) {
            j++;
        }
        if (part[j] == 0) {
            return true;
        }
    }
    return false;
}

void run_cp(Terminal& term, const char* args) {
    char from[16];
    char to[16];
    if (!split_two(args, from, to)) {
        term.print("Usage: cp notes notes2   (names up to 15 characters)\n");
        return;
    }
    int source = find_file(from);
    if (source == -1) {
        term.print("No such file.\n");
        return;
    }
    if (find_file(to) != -1) {
        term.print("A file with that name already exists.\n");
        return;
    }
    int slot = create_file(to);
    if (slot == -1) {
        term.print("No free file slots (max 16).\n");
        return;
    }
    unsigned int size = files[source].size;
    if (size > 0) {
        char* data = (char*)kmalloc(size + 1);
        if (data == 0) {
            files[slot].used = false;
            term.print("Out of memory!\n");
            return;
        }
        for (unsigned int k = 0; k < size; k++) {
            data[k] = files[source].data[k];
        }
        data[size] = 0;
        files[slot].data = data;
        files[slot].size = size;
    }
    if (disk_present) {
        disk_save(term);
    }
    term.print("Copied ");
    term.print(from);
    term.print(" to ");
    term.print(to);
    term.print("\n");
}

void run_mv(Terminal& term, const char* args) {
    char from[16];
    char to[16];
    if (!split_two(args, from, to)) {
        term.print("Usage: mv oldname newname   (names up to 15 characters)\n");
        return;
    }
    int source = find_file(from);
    if (source == -1) {
        term.print("No such file.\n");
        return;
    }
    if (find_file(to) != -1) {
        term.print("A file with that name already exists.\n");
        return;
    }
    copy_text(files[source].name, to);
    if (disk_present) {
        disk_save(term);
    }
    term.print("Renamed ");
    term.print(from);
    term.print(" to ");
    term.print(to);
    term.print("\n");
}

void run_find(Terminal& term, const char* part) {
    int count = 0;
    for (int i = 0; i < 16; i++) {
        if (files[i].used && contains_text(files[i].name, part)) {
            term.print(files[i].name);
            term.print("  ");
            print_number(term, files[i].size);
            term.print(" bytes\n");
            count++;
        }
    }
    if (count == 0) {
        term.print("No files match.\n");
    }
}

void run_wc(Terminal& term, const char* name) {
    int slot = find_file(name);
    if (slot == -1) {
        term.print("No such file.\n");
        return;
    }
    unsigned int size = files[slot].size;
    unsigned int lines = 0;
    unsigned int words = 0;
    bool in_word = false;
    for (unsigned int k = 0; k < size; k++) {
        char c = files[slot].data[k];
        if (c == '\n') {
            lines++;
        }
        if (c == ' ' || c == '\n' || c == '\t') {
            in_word = false;
        } else if (!in_word) {
            in_word = true;
            words++;
        }
    }
    if (size > 0 && files[slot].data[size - 1] != '\n') {
        lines++;
    }
    print_number(term, lines);
    term.print(" lines, ");
    print_number(term, words);
    term.print(" words, ");
    print_number(term, size);
    term.print(" characters\n");
}

// Runs the crypto library self test (gfx_crypto_test.cpp) and returns a text report.
extern "C" int crypto_selftest(char* report, int capacity);

// Network commands (net, ping, nslookup, httpget) live in gfx_net.cpp; it prints through this small helper.
Terminal* net_term = 0;
void net_print(const char* text) {
    if (net_term) net_term->print(text);
}

// ---- whole-drive encryption: "driveenc status | on | off | adduser <name>" (see gfx_vol.h and docs/drive-encryption.md)
static void read_password(Terminal& term, char* buf, int max);
static Terminal* g_dterm = 0;
static unsigned int g_dlast = 0xFFFFFFFFu;
static void drive_progress(unsigned int done, unsigned int total) {
    unsigned int pct = total ? (unsigned int)(((unsigned long long)done * 100u) / total) : 100u;   // (32 bit math only: no 64 bit division in the kernel)
    (void)pct;
    unsigned int p = total >= 100 ? done / (total / 100) : 100;
    if (p > 100) p = 100;
    if (p == g_dlast || !g_dterm) return;
    g_dlast = p;
    if (p % 10 == 0) { char b[16]; int n = 0; if (p >= 100) b[n++] = '1'; if (p >= 10) b[n++] = (char)('0' + (p / 10) % 10); b[n++] = (char)('0' + p % 10); b[n++] = '%'; b[n++] = ' '; b[n] = 0; g_dterm->print(b); }
}
static bool confirm_word(Terminal& term, const char* prompt, const char* word) {
    term.print(prompt);
    char line[16]; int n = 0;
    for (;;) {
        char c = read_key();
        if (c == '\n') break;
        if (c == '\b') { if (n > 0) { n--; term.print("\b \b"); } continue; }
        if (c >= 32 && c < 127 && n < 15) { line[n++] = c; char s[2] = { c, 0 }; term.print(s); }
    }
    line[n] = 0; term.print("\n");
    return str_equal(line, word);
}
// ---- installer: "install" lists the disks, "install <n>" copies XIE onto disk n (see gfx_install.h for the safety rules) ----
static Terminal* g_inst_term = 0;
static unsigned int g_inst_last = 101;
static void inst_progress(unsigned int done, unsigned int total) {
    unsigned int pct = total ? (done >> 8) * 100 / ((total >> 8) ? (total >> 8) : 1) : 100;   // (>> 8 keeps it in 32 bits)
    if (pct > 100) pct = 100;
    if (pct / 10 == g_inst_last / 10) return;               // a line every 10 %
    g_inst_last = pct;
    char s[8]; int n = 0; if (pct >= 100) s[n++] = '1'; if (pct >= 10) s[n++] = (char)('0' + (pct / 10) % 10); s[n++] = (char)('0' + pct % 10); s[n++] = '%'; s[n++] = ' '; s[n] = 0;
    g_inst_term->print(s);
}
static void print_mb(Terminal& term, unsigned int sectors) {   // sectors -> "123 MB"
    char s[12]; int n = 0; unsigned int v = sectors / 2048; char t[12]; int k = 0;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (k) s[n++] = t[--k]; s[n] = 0;
    term.print(s); term.print(" MB");
}
static void install_cmd(Terminal& term, const char* arg) {
    while (*arg == ' ') arg++;
    unsigned int need = install_source_size();
    if (!need) { term.print("The installer copies the USB stick XIE is running from. Start XIE from the stick first (UEFI), then type install.\n"); return; }
    InstDisk d[6];
    int nd = install_list(d, 6, need);
    if (arg[0] == 0) {
        term.print("XIE installer. It copies this USB stick ("); print_mb(term, need); term.print(") onto an internal disk.\nDisks:\n");
        if (!nd) term.print("  none found (SATA and NVMe disks are supported)\n");
        for (int i = 0; i < nd; i++) {
            char num[4] = { ' ', (char)('1' + i), ' ', 0 }; term.print(num);
            term.print(d[i].bus == 0 ? " SATA  " : " NVMe  "); term.print(d[i].model); term.print(", "); print_mb(term, d[i].sectors);
            term.print(": "); term.print(install_why(d[i], need)); term.print("\n");
        }
        term.print("To install: install <number>   (it asks before it erases anything)\n");
        return;
    }
    int k = arg[0] - '1';
    bool other_ok = starts_with(arg + 1, " --erase-other-data");
    if (k < 0 || k >= nd || (arg[1] != 0 && !other_ok)) { term.print("Unknown disk. Type install to see the list.\n"); return; }
    InstDisk& t = d[k];
    if (t.state == INST_NO) { term.print("This disk cannot be used: "); term.print(install_why(t, need)); term.print("\n"); return; }
    if (t.state == INST_OTHER && !other_ok) {
        term.print("This disk has other data on it (maybe Windows, Linux or your files). XIE leaves it alone.\n"
                   "If you are SURE you want to erase all of it, type:  install "); char c[2] = { arg[0], 0 }; term.print(c); term.print(" --erase-other-data\n");
        return;
    }
    term.print("\nDisk: "); term.print(t.model); term.print(", "); print_mb(term, t.sectors); term.print("\n");
    term.print(t.state == INST_OTHER ? "EVERYTHING on this disk will be erased: Windows, Linux, all files. It cannot be undone.\n"
                                     : "Everything on this disk will be replaced by XIE.\n");
    if (!confirm_word(term, "Type ERASE to go on (anything else stops): ", "ERASE")) { term.print("Stopped. Nothing was written.\n"); return; }
    if (t.state == INST_OTHER) {
        char want[2] = { arg[0], 0 };
        if (!confirm_word(term, "Last check: type the disk number again: ", want)) { term.print("Stopped. Nothing was written.\n"); return; }
    }
    term.print("Installing. Do not switch the PC off.\n");
    g_inst_term = &term; g_inst_last = 101;
    const char* err = install_run(t, inst_progress);
    term.print("\n");
    if (err) { term.print("The install did NOT finish: "); term.print(err); term.print("\nThe disk may be half written. XIE will not start from it. You can run install again.\n"); return; }
    term.print("Done, and checked. Shut down, take the stick out, and start the PC from this disk\n"
               "(in the firmware's boot menu it is the disk with the name above; Secure Boot must stay off).\n");
}

static void driveenc_cmd(Terminal& term, const char* arg) {
    while (*arg == ' ') arg++;
    int st = vol_state();
    int kind = blk_kind();
    if (arg[0] == 0 || str_equal(arg, "status")) {
        if (kind != 1 && kind < 3) { term.print(kind == 2 ? "Drive encryption does not work when XIE reads its disk through the BIOS (old start-up). Start XIE through UEFI.\n"
                                              : "There is no data drive in this session.\n"); return; }
        if (st == 0) term.print("The data drive is NOT encrypted.   Type: driveenc on\n");
        else if (st == 1) { term.print("The data drive is encrypted and LOCKED. It opens when you log on with the password of an account that has a key.\n"
                                       "Your account ("); term.print(gdlg_user); term.print(") has no key, or the drive was not opened at log-on.\n"); }
        else if (st == 3) term.print("The data drive is marked encrypted but its header or conversion is damaged. Restore it from your copy (python tools/xiedrive.py / pack_media.py).\n");
        else {
            term.print("The data drive is encrypted (AES-128-XTS) and open. Accounts with a key:");
            for (int i = 0; i < 6; i++) { char nm[16]; if (vol_slot_name(i, nm)) { term.print(" "); term.print(nm); } }
            term.print("\nType: driveenc adduser <name>   or   driveenc off\n");
        }
        return;
    }
    if (kind != 1 && kind < 3) { term.print("Drive encryption needs a data partition (USB stick, SATA, NVMe or the separate data drive).\n"); return; }
    char pw[64];
    if (str_equal(arg, "on")) {
        if (st != 0) { term.print(st == 3 ? "The drive is damaged: see driveenc status.\n" : "The drive is already encrypted.\n"); return; }
        term.print("This encrypts EVERYTHING on the data drive, in place, with your log-on password (account "); term.print(gdlg_user); term.print(").\n");
        term.print("It takes a while (about 1 minute per 100 MB or more). Do NOT switch off or reset until it says Done:\n");
        term.print("a power cut half way can destroy the drive. Make a copy of your files first!\n");
        if (!confirm_word(term, "Type YES to go on: ", "YES")) { term.print("Nothing was changed.\n"); return; }
        term.print("Your password: "); read_password(term, pw, 64);
        int c = logon_check_password(gdlg_user, pw);
        if (c != 0) { term.print(c == 4 ? "Your account has no password. Set one first (passwd).\n" : c == 3 ? "Too many wrong tries. Wait a little.\n" : "Wrong password. Nothing was changed.\n"); crypto_secure_wipe(pw, 64); return; }
        term.print("Encrypting: "); g_dterm = &term; g_dlast = 0xFFFFFFFFu;
        int r = vol_encrypt(gdlg_user, pw, drive_progress);
        crypto_secure_wipe(pw, 64);
        if (r == 0) { fat_mount(); cfg_init(); term.print("\nDone. The data drive is encrypted and open. At the next log-on your password opens it by itself.\n"); }
        else if (r == 3) term.print("\nThis drive has no room for the encryption header (it needs an empty gap before the FAT32 partition: make the drive with tools/xiedrive.py).\n");
        else if (r == 4) term.print("\nDISK ERROR during the conversion. The drive may be half converted: restore your files from your copy.\n");
        else term.print("\nCould not encrypt (out of memory or bad input).\n");
    } else if (str_equal(arg, "off")) {
        if (st != 2) { term.print(st == 0 ? "The drive is not encrypted.\n" : "The drive must be open (logged on with a key) to switch encryption off.\n"); return; }
        term.print("This decrypts the whole data drive again. Do NOT switch off until it says Done.\n");
        if (!confirm_word(term, "Type YES to go on: ", "YES")) { term.print("Nothing was changed.\n"); return; }
        term.print("Your password: "); read_password(term, pw, 64);
        int c = logon_check_password(gdlg_user, pw);
        crypto_secure_wipe(pw, 64);
        if (c != 0) { term.print("Wrong password (or locked). Nothing was changed.\n"); return; }
        term.print("Decrypting: "); g_dterm = &term; g_dlast = 0xFFFFFFFFu;
        int r = vol_decrypt(drive_progress);
        if (r == 0) { fat_mount(); term.print("\nDone. The data drive is a normal (plain) drive again.\n"); }
        else term.print("\nDISK ERROR during the conversion. Restore xie-drive.vhd from your copy.\n");
    } else if (starts_with(arg, "adduser ")) {
        const char* nm = arg + 8; while (*nm == ' ') nm++;
        if (st != 2) { term.print("The drive must be encrypted and open first.\n"); return; }
        term.print("Password of "); term.print(nm); term.print(": "); read_password(term, pw, 64);
        int c = logon_check_password(nm, pw);
        if (c != 0) { term.print(c == 1 ? "There is no such account.\n" : c == 4 ? "That account has no password.\n" : c == 3 ? "Too many wrong tries. Wait a little.\n" : "Wrong password. Nothing was changed.\n"); crypto_secure_wipe(pw, 64); return; }
        term.print("Working (this takes a moment)...\n");
        int r = vol_add_user(nm, pw);
        crypto_secure_wipe(pw, 64);
        term.print(r == 0 ? "Done: that account now opens the data drive at log-on.\n" : r == 1 ? "All 6 key slots are used.\n" : "Could not add the key.\n");
    } else {
        term.print("Usage: driveenc status | on | off | adduser <name>\n");
    }
}

// ---- encrypted files: "lock /Documents/a.txt" -> a.txt.xvlt (XChaCha20-Poly1305, key from your password via Argon2id); "unlock" reverses it
static void read_password(Terminal& term, char* buf, int max) {
    int n = 0;
    for (;;) {
        char c = read_key();
        if (c == '\n') break;
        if (c == '\b') { if (n > 0) { n--; term.print("\b \b"); } continue; }
        if (c >= 32 && c < 127 && n < max - 1) { buf[n++] = c; term.print("*"); }
    }
    buf[n] = 0;
    term.print("\n");
}
// Same thing for the Terminal's own files (the ones you make with edit/append/save): "lock notes" -> "notes.xvlt", "unlock notes.xvlt" -> "notes".
static void vault_file_cmd(Terminal& term, bool lock, const char* name) {
    int slot = find_file(name);
    if (slot < 0) { term.print("No such file. (Terminal files have short names; for the data drive use a path like /Documents/a.txt)\n"); return; }
    unsigned int size = files[slot].size;
    int nl = 0; while (name[nl]) nl++;
    char outn[16]; int on = 0;
    if (lock) {
        if (nl > 10) { term.print("The name is too long to add .xvlt (10 letters at most).\n"); return; }
        for (int i = 0; i < nl; i++) outn[on++] = name[i];
        const char* ext = ".xvlt"; for (int j = 0; ext[j]; j++) outn[on++] = ext[j];
    } else {
        if (nl > 5 && str_equal(name + nl - 5, ".xvlt")) { for (int i = 0; i < nl - 5; i++) outn[on++] = name[i]; }
        else { term.print("That is not a .xvlt file.\n"); return; }
    }
    outn[on] = 0;
    if (find_file(outn) >= 0) { term.print("A file named "); term.print(outn); term.print(" already exists. Remove it first (rm).\n"); return; }
    if (size == 0 || files[slot].data == 0) { term.print("The file is empty.\n"); return; }
    if (lock && size + VAULT_OVERHEAD > FILE_MAX) { term.print("The file is too big to lock (limit about 16 KB).\n"); return; }
    char pw[64]; char pw2[64];
    term.print("Password: "); read_password(term, pw, 64);
    if (pw[0] == 0) { term.print("Cancelled.\n"); return; }
    if (lock) {
        term.print("Again:    "); read_password(term, pw2, 64);
        if (!str_equal(pw, pw2)) { term.print("The passwords differ. Nothing was changed.\n"); crypto_secure_wipe(pw, 64); crypto_secure_wipe(pw2, 64); return; }
        crypto_secure_wipe(pw2, 64);
    }
    unsigned int outsize = lock ? size + VAULT_OVERHEAD : (size >= VAULT_OVERHEAD ? size - VAULT_OVERHEAD : 0);
    unsigned char* out = (unsigned char*)kmalloc(outsize + 8);
    if (!out || outsize == 0) { term.print("Not a valid vault file, or out of memory.\n"); crypto_secure_wipe(pw, 64); if (out) kfree(out); return; }
    term.print(lock ? "Encrypting (about a second)...\n" : "Decrypting (about a second)...\n");
    int rc = lock ? vault_seal((const uint8_t*)files[slot].data, size, pw, out) : vault_open((const uint8_t*)files[slot].data, size, pw, out);
    crypto_secure_wipe(pw, 64);
    if (rc < 0 || (lock && rc == 0)) {
        term.print(lock ? "Encryption failed.\n" : "Wrong password, or the file was changed. Nothing was written.\n");
        kfree(out); return;
    }
    int ns = create_file(outn);
    if (ns < 0) { term.print("No free file slot (16 files at most).\n"); kfree(out); return; }
    files[ns].data = (char*)out; files[ns].size = outsize;
    // the original goes away (its memory is wiped first)
    crypto_secure_wipe(files[slot].data, size);
    kfree(files[slot].data); files[slot].data = 0; files[slot].size = 0; files[slot].used = false;
    term.print(lock ? "Locked: " : "Unlocked: "); term.print(outn); term.print("   (the original was removed; run save to keep it on the disk)\n");
}
static void vault_cmd(Terminal& term, bool lock, const char* path) {
    if (path[0] != '/') { vault_file_cmd(term, lock, path); return; }
    if (!fat_ok()) { term.print("No data drive.\n"); return; }
    int pl = 0; while (path[pl]) pl++;
    if (pl < 2 || pl > 200 || path[0] != '/') { term.print("Use a Terminal file name (like notes) or a full path (like /Documents/notes.txt)\n"); return; }
    FatEntry e;
    if (!fat_resolve(path, &e) || e.size == 0 || e.size > 4u * 1024 * 1024) { term.print("File not found, empty, or bigger than 4 MB.\n"); return; }
    char pw[64]; char pw2[64];
    term.print("Password: "); read_password(term, pw, 64);
    if (pw[0] == 0) { term.print("Cancelled.\n"); return; }
    if (lock) {
        term.print("Again:    "); read_password(term, pw2, 64);
        if (!str_equal(pw, pw2)) { term.print("The passwords differ. Nothing was changed.\n"); crypto_secure_wipe(pw, 64); crypto_secure_wipe(pw2, 64); return; }
        crypto_secure_wipe(pw2, 64);
    }
    unsigned int size = e.size;
    unsigned char* plain = (unsigned char*)kmalloc(size + 4);
    unsigned char* box = (unsigned char*)kmalloc(size + VAULT_OVERHEAD + 4);
    if (!plain || !box) { term.print("Out of memory.\n"); crypto_secure_wipe(pw, 64); return; }
    unsigned int got = 0;
    if (lock) {
        if (!fat_read_file(path, plain, size, &got) || got != size) term.print("Read error.\n");
        else {
            term.print("Encrypting (about a second)...\n");
            char outp[224]; int i = 0; while (path[i]) { outp[i] = path[i]; i++; }
            const char* ext = ".xvlt"; for (int j = 0; ext[j]; j++) outp[i++] = ext[j]; outp[i] = 0;
            if (vault_seal(plain, size, pw, box) <= 0) term.print("Encryption failed.\n");
            else if (!fat_write_file(outp, box, size + VAULT_OVERHEAD)) term.print("Could not write the .xvlt file.\n");
            else {
                // check that the new file really opens before touching the original
                unsigned int g2 = 0;
                if (fat_read_file(outp, box, size + VAULT_OVERHEAD, &g2) && g2 == size + VAULT_OVERHEAD && vault_open(box, g2, pw, plain) >= 0) {
                    fat_delete(&e);
                    term.print("Locked. The original was deleted; the encrypted copy is "); term.print(outp); term.print("\n");
                } else term.print("Verification failed: the original was kept.\n");
            }
        }
    } else {
        if (size < VAULT_OVERHEAD || !fat_read_file(path, box, size, &got) || got != size) term.print("Not a valid vault file.\n");
        else {
            term.print("Decrypting (about a second)...\n");
            if (vault_open(box, size, pw, plain) < 0) term.print("Wrong password, or the file was changed. Nothing was written.\n");
            else {
                char outp[224]; int i = 0; while (path[i]) { outp[i] = path[i]; i++; }
                if (i > 5 && str_equal(path + i - 5, ".xvlt")) { i -= 5; outp[i] = 0; } else { const char* ext = ".dec"; for (int j = 0; ext[j]; j++) outp[i++] = ext[j]; outp[i] = 0; }
                if (fat_write_file(outp, plain, size - VAULT_OVERHEAD)) { fat_delete(&e); term.print("Unlocked: "); term.print(outp); term.print("\n"); }
                else term.print("Could not write the output file.\n");
            }
        }
    }
    crypto_secure_wipe(pw, 64);
    crypto_secure_wipe(plain, size);
    kfree(plain); kfree(box);
}

void run_command(Terminal& term, const char* command) {
    if (command[0] == 0) {
        return;
    }
    net_term = &term;

    if (str_equal(command, "help")) {
        term.print("Commands:\n");
        term.print(" help clear about hi credits uptime ticks green echo <text>\n");
        term.print(" mem alloc free N memtest history calc <a> <op> <b>\n");
        term.print(" ls touch write append edit cat rm save load disk\n");
        term.print(" cp <a> <b>   mv <a> <b>   find <text>   wc <file>\n");
        term.print(" net   ping <host>   nslookup <name>   httpget <host> <path> [port]\n");
        term.print(" netlog   (who XIE talked to)   netblock on / off   (cut the network)\n");
        term.print(" programs run <name>   tasks spawn <name> kill <name>\n");
        term.print(" beep beep <hz> tune sound on/off sound mouse reboot\n");
        term.print(" passwd   (change your log-on password)\n");
        term.print(" driveenc status|on|off|adduser <name>   (encrypt the whole data drive)\n");
        term.print(" install   (copy XIE from the USB stick onto an internal disk; asks first)\n");
        term.print(" lock <file>, unlock <file>   (encrypt / decrypt a file with a password; file = name or /path)\n");
    term.print(" cryptotest   (checks the crypto library against official test vectors)\n");
        term.print(" Tip: press Tab to finish a command or file name.\n");
    } else if (str_equal(command, "clear")) {
        term.clear();
    } else if (str_equal(command, "about")) {
        term.print("XIE - my own OS, written in C++ and assembly.\n");
    } else if (str_equal(command, "hi")) {
        term.print("Hello from XIE!\n");
    } else if (str_equal(command, "credits")) {
        term.print("XIE was built from scratch by me.\n");
    } else if (str_equal(command, "uptime")) {
        term.print("Uptime: ");
        print_number(term, ticks / 100);
        term.print(" seconds\n");
    } else if (str_equal(command, "ticks")) {
        term.print("Ticks: ");
        print_number(term, ticks);
        term.print("\n");
    } else if (str_equal(command, "history")) {
        if (history_count == 0) {
            term.print("No history yet.\n");
        } else {
            for (int i = 0; i < history_count; i++) {
                print_number(term, i + 1);
                term.print(". ");
                term.print(history[i]);
                term.print("\n");
            }
        }
    } else if (str_equal(command, "mem")) {
        unsigned int used = 0;
        unsigned int available = 0;
        unsigned int blocks = 0;
        Block* current = heap_first;
        while (current != 0) {
            if (current->free) {
                available = available + current->size;
            } else {
                used = used + current->size;
            }
            blocks++;
            current = current->next;
        }
        term.print("Heap used: ");
        print_number(term, used);
        term.print(" bytes, free: ");
        print_number(term, available);
        term.print(" bytes, blocks: ");
        print_number(term, blocks);
        term.print("\n");
    } else if (str_equal(command, "alloc")) {
        int slot = -1;
        for (int i = 0; i < 8; i++) {
            if (slots[i] == 0) {
                slot = i;
                break;
            }
        }
        if (slot == -1) {
            term.print("All 8 slots are used. Free one first.\n");
        } else {
            void* block = kmalloc(1024);
            if (block == 0) {
                term.print("Out of memory!\n");
            } else {
                slots[slot] = block;
                term.print("Slot ");
                print_number(term, slot);
                term.print(": 1024 bytes at address ");
                print_number(term, (__UINTPTR_TYPE__)block);
                term.print("\n");
            }
        }
    } else if (starts_with(command, "free ")) {
        int slot = command[5] - '0';
        if (slot < 0 || slot > 7 || command[6] != 0) {
            term.print("Usage: free 0 (any slot from 0 to 7)\n");
        } else if (slots[slot] == 0) {
            term.print("That slot is empty.\n");
        } else {
            kfree(slots[slot]);
            slots[slot] = 0;
            term.print("Freed slot ");
            print_number(term, slot);
            term.print(".\n");
        }
    } else if (str_equal(command, "memtest")) {
        unsigned char* test = (unsigned char*)kmalloc(256);
        if (test == 0) {
            term.print("Out of memory!\n");
        } else {
            for (int i = 0; i < 256; i++) {
                test[i] = i;
            }
            bool ok = true;
            for (int i = 0; i < 256; i++) {
                if (test[i] != i) {
                    ok = false;
                }
            }
            kfree(test);
            if (ok) {
                term.print("Memory test passed.\n");
            } else {
                term.print("Memory test FAILED.\n");
            }
        }
    } else if (str_equal(command, "ls")) {
        int count = 0;
        for (int i = 0; i < 16; i++) {
            if (files[i].used) {
                term.print(files[i].name);
                term.print("  ");
                print_number(term, files[i].size);
                term.print(" bytes\n");
                count++;
            }
        }
        if (count == 0) {
            term.print("No files yet. Try: touch notes\n");
        }
    } else if (starts_with(command, "touch ")) {
        const char* name = command + 6;
        if (!valid_name(name)) {
            term.print("Name must be 1 to 15 characters with no spaces.\n");
        } else if (find_file(name) != -1) {
            term.print("That file already exists.\n");
        } else if (create_file(name) == -1) {
            term.print("No free file slots (max 16).\n");
        } else {
            term.print("Created ");
            term.print(name);
            term.print("\n");
        }
    } else if (starts_with(command, "write ")) {
        run_write(term, command + 6);
    } else if (starts_with(command, "append ")) {
        run_append(term, command + 7);
    } else if (starts_with(command, "edit ")) {
        run_edit(term, command + 5);
    } else if (starts_with(command, "cat ")) {
        int slot = find_file(command + 4);
        if (slot == -1) {
            term.print("No such file.\n");
        } else if (files[slot].size == 0) {
            term.print("(empty)\n");
        } else {
            term.print(files[slot].data);
            term.print("\n");
        }
    } else if (starts_with(command, "rm ")) {
        int slot = find_file(command + 3);
        if (slot == -1) {
            term.print("No such file.\n");
        } else {
            if (files[slot].data != 0) {
                kfree(files[slot].data);
            }
            files[slot].data = 0;
            files[slot].size = 0;
            files[slot].used = false;
            term.print("Removed.\n");
        }
    } else if (starts_with(command, "cp ")) {
        run_cp(term, command + 3);
    } else if (starts_with(command, "mv ")) {
        run_mv(term, command + 3);
    } else if (starts_with(command, "find ")) {
        run_find(term, command + 5);
    } else if (starts_with(command, "wc ")) {
        run_wc(term, command + 3);
    } else if (str_equal(command, "save")) {
        int count = disk_save(term);
        if (count >= 0) {
            term.print("Saved ");
            print_number(term, count);
            term.print(" file(s) to the data disk.\n");
        }
    } else if (str_equal(command, "load")) {
        int count = disk_load();
        if (count < 0) {
            term.print("Could not load. Is the data disk attached?\n");
        } else if (count == 0) {
            term.print("The data disk has no saved files yet.\n");
        } else {
            term.print("Loaded ");
            print_number(term, count);
            term.print(" file(s) from the data disk.\n");
        }
    } else if (str_equal(command, "disk")) {
        if (disk_present) {
            term.print("Data disk: found.\n");
        } else {
            term.print("Data disk: not found. Start QEMU with the second drive.\n");
        }
    } else if (str_equal(command, "programs")) {
        for (int i = 0; i < 6; i++) {
            if (program_names[i] != 0) {
                term.print(program_names[i]);
                term.print("\n");
            }
        }
    } else if (starts_with(command, "run ")) {
        run_program(term, command + 4);
    } else if (str_equal(command, "tasks")) {
        for (int i = 0; i < 4; i++) {
            if (tasks[i].used) {
                print_number(term, i);
                term.print(". ");
                term.print(tasks[i].name);
                term.print("\n");
            }
        }
    } else if (starts_with(command, "spawn ")) {
        const char* name = command + 6;
        void (*function)() = 0;
        int first = 0;
        int last = 0;
        if (str_equal(name, "spin")) {
            function = task_spin;
            first = 72;
            last = 72;
        } else if (str_equal(name, "count")) {
            function = task_count;
            first = 64;
            last = 69;
        } else if (str_equal(name, "blink")) {
            function = task_blink;
            first = 70;
            last = 70;
        }

        if (function == 0) {
            term.print("Unknown task. Try: spin, count, blink\n");
        } else {
            bool running = false;
            for (int i = 1; i < 4; i++) {
                if (tasks[i].used && str_equal(tasks[i].name, name)) {
                    running = true;
                }
            }
            if (running) {
                term.print("That task is already running.\n");
            } else {
                int result = spawn_task(name, function, first, last);
                if (result == -1) {
                    term.print("No free task slots (max 3 background tasks).\n");
                } else if (result == -2) {
                    term.print("Out of memory!\n");
                } else {
                    term.print("Started ");
                    term.print(name);
                    term.print("\n");
                }
            }
        }
    } else if (starts_with(command, "kill ")) {
        if (kill_task(command + 5)) {
            term.print("Stopped.\n");
        } else {
            term.print("No such task. Type tasks to see them.\n");
        }
    } else if (str_equal(command, "beep")) {
        if (!sound_enabled) {
            term.print("Sound is off. Type: sound on\n");
        } else {
            beep(800, 20);
        }
    } else if (starts_with(command, "beep ")) {
        int position = 5;
        int frequency = 0;
        if (!sound_enabled) {
            term.print("Sound is off. Type: sound on\n");
        } else if (parse_int(command, position, frequency) && frequency >= 40 && frequency <= 5000) {
            beep(frequency, 30);
        } else {
            term.print("Usage: beep 440   (a number from 40 to 5000)\n");
        }
    } else if (str_equal(command, "tune")) {
        if (!sound_enabled) {
            term.print("Sound is off. Type: sound on\n");
        } else {
            for (int i = 0; i < 8; i++) {
                beep(scale_notes[i], 18);
                wait_ticks(20);
            }
            for (int i = 6; i >= 0; i--) {
                beep(scale_notes[i], 18);
                wait_ticks(20);
            }
        }
    } else if (str_equal(command, "sound on")) {
        sound_enabled = true;
        beep(800, 10);
        term.print("Sound is on.\n");
    } else if (str_equal(command, "sound off")) {
        sound_enabled = false;
        speaker_off();
        term.print("Sound is off.\n");
    } else if (str_equal(command, "sound")) {
        if (sound_enabled) {
            term.print("Sound is on. Type: sound off\n");
        } else {
            term.print("Sound is off. Type: sound on\n");
        }
    } else if (str_equal(command, "mouse")) {
        if (mouse_present) {
            term.print("Mouse: found. Packets received: ");
            print_number(term, mouse_packets);
            term.print("\nPosition: x=");
            print_number(term, mouse_x);
            term.print(" y=");
            print_number(term, mouse_y);
            term.print("\n");
        } else {
            term.print("Mouse: not found.\n");
        }
    } else if (str_equal(command, "reboot")) {
        term.print("Restarting...\n");
        reboot_now();
    } else if (starts_with(command, "calc ")) {
        run_calc(term, command + 5);
    } else if (str_equal(command, "cryptotest")) {
        term.print("Running crypto self test (takes about a second)...\n");
        char report[1024];
        crypto_selftest(report, 1024);
        term.print(report);
    } else if (str_equal(command, "green")) {
        term.color = 0x0a;
        term.print("Text is now green.\n");
    } else if (starts_with(command, "echo ")) {
        term.print(command + 5);
        term.print("\n");
    } else if (str_equal(command, "hwinfo")) {
        char hb[700];
        usb_report(hb, sizeof(hb));
        term.print("XIE hardware report (send this if something does not work):\n");
        term.print("XIE build: uapp48 (CPU speed asks the CPU first)\n");
        term.print(hb);
        char hb2[500]; ahci_report(hb2, sizeof(hb2)); term.print(hb2);
        char hb3[300]; nvme_report(hb3, sizeof(hb3)); term.print(hb3);
        term.print(g_disk_nvme ? "System disk: the XIE partition on an NVMe SSD\n" : g_disk_ahci ? "System disk: the XIE partition on a SATA disk\n" : g_disk_usb ? "System disk: the XIE partition on the USB stick\n" : (disk_present ? "System disk: IDE/ATA\n" : "System disk: NONE (no profile or settings can be saved)\n"));
        term.print(blk_present() ? (blk_kind() == 3 ? "Data drive: found (partition on the USB stick)\n" : blk_kind() == 4 ? "Data drive: found (partition on the SATA disk)\n" : blk_kind() == 5 ? "Data drive: found (partition on the NVMe SSD)\n" : (blk_kind() == 1 ? "Data drive: found (IDE)\n" : "Data drive: found\n")) : "Data drive: none\n");
        char hb4[400]; hda_report(hb4, sizeof(hb4)); term.print(hb4);
        char hb5[300]; acpi_report(hb5, sizeof(hb5)); term.print(hb5);
        term.print(mouse_present ? "Mouse: found\n" : "Mouse: none\n");
        term.print(gfx_ok ? "Screen: graphics mode ok\n" : "Screen: text mode only\n");
    } else if (str_equal(command, "security")) {
        term.print("XIE security status (honest version)\n");
        term.print(" [on ] log-on passwords: Argon2id + salt + lockout\n");
        term.print(" [on ] kernel stack canary (random each boot)\n");
        term.print(" [on ] paging: kernel code read-only, NULL page unmapped\n");
        term.print(g_nx_on ? " [on ] NX: data and stacks can not be run as code (PAE paging)\n" : " [off] NX: this CPU has no PAE/NX\n");
        term.print(g_ro_on ? " [on ] Read-only tables: the interrupt table and segment table can not be changed after boot\n" : " [off] Read-only tables: not available on this CPU\n");
        term.print(g_smap_on ? " [on ] SMAP: the kernel can not read or write app memory by accident\n" : " [off] SMAP: this CPU does not offer it\n");
        term.print(g_smep_on ? " [on ] SMEP: the kernel can not run code from app memory\n" : " [off] SMEP: this CPU does not offer it\n");
        term.print(" [on ] Terminal programs run in ring 3 (sandbox)\n");
        term.print(" [on ] encrypted files: lock / unlock\n");
        term.print(net_up() ? " [on ] network: online (DHCP)\n" : " [off] network: offline\n");
        term.print(uapp_ready() ? " [part] GUI apps: Notepad, Calculator, Clock, Paint, Minesweeper, Help, Pictures, Code, Files, Photo Lab, Media Player, Video Editor, Settings, Task Manager, System Properties, PDF Reader, Calendar, To-Do, Unit Converter and the Assistant run in ring 3 (sandboxed, own box each); the secure-connection (TLS) code runs in its own box too; Beats (beat maker) runs in a box; the others still run in ring 0\n"
                                : " [off] GUI apps still run in ring 0 (this PC/session cannot run the app sandbox)\n");
        term.print(" [on ] TLS 1.3: https:// sites are checked, http:// is NOT encrypted\n");
        term.print(" [on ] firewall: no listeners, no ping, bogus packets dropped\n");
        term.print(vol_state() == 2 ? " [on ] data drive encrypted: AES-128-XTS, key from your password\n"
                 : vol_state() == 1 ? " [on ] data drive encrypted and locked (no key for this account)\n"
                 : " [off] data drive not encrypted (type: driveenc on)\n");
        term.print(" [off] no VPN\n");
        term.print("See docs/security.md for details.\n");
    } else if (str_equal(command, "install") || starts_with(command, "install ")) {
        install_cmd(term, command + 7);
    } else if (str_equal(command, "driveenc") || starts_with(command, "driveenc ")) {
        driveenc_cmd(term, command + 8);
    } else if (str_equal(command, "passwd")) {
        char oldp[64], p1[64], p2[64];
        term.print("Changing the password for "); term.print(gdlg_user); term.print(".\n");
        term.print("Old password: "); read_password(term, oldp, 64);
        term.print("New password: "); read_password(term, p1, 64);
        term.print("Again:        "); read_password(term, p2, 64);
        if (!str_equal(p1, p2)) term.print("The two new passwords differ. Nothing was changed.\n");
        else {
            term.print("Working (this takes a moment)...\n");
            int r = logon_change_password(oldp, p1);
            if (r == 0) term.print("Password changed. Use the new one next time you log on.\n");
            else if (r == 2) term.print("The old password is wrong. Nothing was changed.\n");
            else if (r == 3) term.print("Too many wrong tries. Wait a little and try again.\n");
            else if (r == 4) term.print("The new password cannot be empty.\n");
            else if (r == 5) term.print("The data drive key could not be re-sealed. Nothing was changed.\n");
            else term.print("Could not find your profile.\n");
        }
        crypto_secure_wipe(oldp, 64); crypto_secure_wipe(p1, 64); crypto_secure_wipe(p2, 64);
    } else if (starts_with(command, "lock ")) {
        vault_cmd(term, true, command + 5);
    } else if (starts_with(command, "unlock ")) {
        vault_cmd(term, false, command + 7);
    } else if (net_command(command, net_print)) {
        // handled by the network stack (net / ping / nslookup / httpget)
    } else {
        term.print("Unknown command: ");
        term.print(command);
        term.print("\n");
    }
}

void put_at(Terminal& term, int row, int col, unsigned char ch, unsigned char color) {
    term.screen[row * 80 + col] = (color << 8) | ch;
}

void print_at(Terminal& term, int row, int col, const char* text, unsigned char color) {
    for (int i = 0; text[i] != 0 && col + i < 80; i++) {
        put_at(term, row, col + i, (unsigned char)text[i], color);
    }
}

void fill_rect(Terminal& term, int row, int col, int height, int width, unsigned char color) {
    for (int r = 0; r < height; r++) {
        for (int c = 0; c < width; c++) {
            put_at(term, row + r, col + c, ' ', color);
        }
    }
}

void hide_cursor() {
    gfx_text_caret_on = false;
    outb(0x3D4, 0x0A);
    outb(0x3D5, 0x20);
}

void show_cursor(Terminal& term) {
    gfx_text_caret_on = true;
    outb(0x3D4, 0x0A);
    outb(0x3D5, 0x0E);
    outb(0x3D4, 0x0B);
    outb(0x3D5, 0x0F);
    term.update_cursor();
}

void number_to_text(unsigned int number, char* out) {
    char digits[10];
    int count = 0;
    if (number == 0) {
        digits[0] = '0';
        count = 1;
    }
    while (number > 0) {
        digits[count] = '0' + (number % 10);
        count++;
        number = number / 10;
    }
    for (int i = 0; i < count; i++) {
        out[i] = digits[count - 1 - i];
    }
    out[count] = 0;
}

const int NUM_APPS = 6;
const char* app_names[NUM_APPS] = {"Notes", "Files", "Calculator", "Terminal", "Snake", "Settings"};
const char* app_symbols[NUM_APPS] = {"[=]", "[#]", "[+]", ">_", "~~o", "{*}"};
const char* app_hints[NUM_APPS] = {"write", "browse", "math", "commands", "play", "options"};

unsigned char texture_color() {
    unsigned char bg = theme_desk[theme] >> 4;
    return (bg << 4) | (bg + 8);
}

void draw_frame(Terminal& term, int row, int col, int height, int width, unsigned char color, bool dbl) {
    unsigned char tl = dbl ? 0xC9 : 0xDA;
    unsigned char tr = dbl ? 0xBB : 0xBF;
    unsigned char bl = dbl ? 0xC8 : 0xC0;
    unsigned char br = dbl ? 0xBC : 0xD9;
    unsigned char hz = dbl ? 0xCD : 0xC4;
    unsigned char vt = dbl ? 0xBA : 0xB3;
    fill_rect(term, row, col, height, width, color);
    put_at(term, row, col, tl, color);
    put_at(term, row, col + width - 1, tr, color);
    put_at(term, row + height - 1, col, bl, color);
    put_at(term, row + height - 1, col + width - 1, br, color);
    for (int i = 1; i < width - 1; i++) {
        put_at(term, row, col + i, hz, color);
        put_at(term, row + height - 1, col + i, hz, color);
    }
    for (int r = 1; r < height - 1; r++) {
        put_at(term, row + r, col, vt, color);
        put_at(term, row + r, col + width - 1, vt, color);
    }
}

void draw_shadow(Terminal& term, int row, int col, int height, int width) {
    for (int r = 1; r <= height; r++) {
        if (row + r < 23 && col + width < 80) {
            put_at(term, row + r, col + width, ' ', 0x00);
        }
    }
    for (int c = 1; c <= width; c++) {
        if (row + height < 23 && col + c < 80) {
            put_at(term, row + height, col + c, ' ', 0x00);
        }
    }
}

const char* art_top[NUM_APPS] = {
    "\xDA\xC4\xC4\xC4\xBF", " \xDC\xDC\xDC ", "\xDA\xC4\xC4\xC4\xBF",
    "\xDA\xC4\xC4\xC4\xBF", "\xDA\xC4\xC4\xC4\xBF", "\xDA\xC4\xC4\xC4\xBF"
};
const char* art_mid[NUM_APPS] = {
    "\xB3" "\xF0\xF0\xF0" "\xB3", "\xDB\xDB\xDB\xDB\xDB", "\xB3" "789" "\xB3",
    "\xB3" ">_ " "\xB3", "\xB3" "~~o" "\xB3", "\xB3 " "\x0F" " \xB3"
};
const unsigned char art_fg[NUM_APPS] = {0x0F, 0x0E, 0x0F, 0x0F, 0x0A, 0x0B};
const int menu_rows[9] = {11, 12, 13, 14, 15, 17, 18, 20, 21};

void restart_system(Terminal& term) {
    draw_frame(term, 10, 24, 5, 32, 0x4f, true);
    print_at(term, 12, 33, "Restarting...", 0x4f);
    beep(500, 12);
    wait_ticks(15);
    reboot_now();
}

void shut_down(Terminal& term) {
    hide_cursor();
    fill_rect(term, 0, 0, 25, 80, 0x00);
    const char* message = "It's now safe to turn off your computer.";
    print_at(term, 12, (80 - text_length(message)) / 2, message, 0x06);
    beep(784, 10);
    wait_ticks(12);
    beep(523, 20);
    wait_ticks(30);
    power_off();
}

int menu_item_at(int col, int row) {
    if (col < 3 || col > 22) {
        return -1;
    }
    for (int i = 0; i < 9; i++) {
        if (row == menu_rows[i]) {
            return i;
        }
    }
    return -1;
}

void draw_start_menu(Terminal& term, int menu_sel) {
    unsigned char accent = theme_title[theme];
    draw_frame(term, 10, 0, 13, 24, 0x70, false);
    fill_rect(term, 11, 1, 11, 3, accent);
    int name_length = text_length(os_name);
    if (name_length > 10) {
        name_length = 10;
    }
    for (int i = 0; i < name_length; i++) {
        put_at(term, 21 - name_length + i, 2, os_name[i], accent);
    }
    const char* items[9] = {"Notes", "Files", "Calculator", "Terminal", "Snake", "Settings", "System Info", "Restart...", "Shut Down..."};
    for (int i = 0; i < 9; i++) {
        unsigned char color = (i == menu_sel) ? accent : 0x70;
        fill_rect(term, menu_rows[i], 4, 1, 19, color);
        print_at(term, menu_rows[i], 6, items[i], color);
    }
    for (int c = 4; c < 23; c++) {
        put_at(term, 16, c, 0xC4, 0x70);
        put_at(term, 19, c, 0xC4, 0x70);
    }
}

struct Win {
    bool open;
    int row;
    int col;
    int h;
    int w;
};

Win wins[2] = {{false, 3, 22, 13, 28}, {false, 8, 34, 12, 42}};
int win_order[2] = {0, 1};
const char* win_titles[2] = {"Calculator", "System Info"};
int drag_win = -1;

int calc_acc = 0;
int calc_cur = 0;
char calc_op = 0;
bool calc_new = true;
bool calc_error = false;

void calc_apply() {
    if (calc_op == 0) {
        calc_acc = calc_cur;
    } else if (calc_op == '+') {
        calc_acc = calc_acc + calc_cur;
    } else if (calc_op == '-') {
        calc_acc = calc_acc - calc_cur;
    } else if (calc_op == '*') {
        calc_acc = calc_acc * calc_cur;
    } else if (calc_op == '/') {
        if (calc_cur == 0) {
            calc_error = true;
            calc_acc = 0;
        } else {
            calc_acc = calc_acc / calc_cur;
        }
    }
    calc_cur = calc_acc;
}

bool is_calc_key(char c) {
    return (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '*' || c == '/' ||
           c == '=' || c == 'c' || c == 'C' || c == '\b' || c == '\n';
}

void calc_press(char key) {
    if (key == 'C' || key == 'c') {
        calc_acc = 0;
        calc_cur = 0;
        calc_op = 0;
        calc_new = true;
        calc_error = false;
        return;
    }
    if (calc_error) {
        return;
    }
    if (key == '\n') {
        key = '=';
    }
    if (key >= '0' && key <= '9') {
        if (calc_new) {
            calc_cur = 0;
            calc_new = false;
        }
        if (calc_cur < 100000000) {
            calc_cur = calc_cur * 10 + (key - '0');
        }
    } else if (key == '\b') {
        if (!calc_new) {
            calc_cur = calc_cur / 10;
        }
    } else if (key == '=') {
        if (!calc_new) {
            calc_apply();
        }
        calc_op = 0;
        calc_new = true;
    } else if (key == '+' || key == '-' || key == '*' || key == '/') {
        if (!calc_new) {
            calc_apply();
        }
        calc_op = key;
        calc_new = true;
    }
}

char calc_button_at(int col, int row, int win_col, int win_row) {
    const char keys[16] = {'7', '8', '9', '/', '4', '5', '6', '*', '1', '2', '3', '-', '0', 'C', '=', '+'};
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            int button_row = win_row + 4 + i * 2;
            int button_col = win_col + 2 + j * 6;
            if (row == button_row && col >= button_col - 1 && col <= button_col + 3) {
                return keys[i * 4 + j];
            }
        }
    }
    return 0;
}

int front_window() {
    for (int k = 1; k >= 0; k--) {
        if (wins[win_order[k]].open) {
            return win_order[k];
        }
    }
    return -1;
}

void bring_to_front(int id) {
    int position = 0;
    for (int k = 0; k < 2; k++) {
        if (win_order[k] == id) {
            position = k;
        }
    }
    for (int k = position; k < 1; k++) {
        win_order[k] = win_order[k + 1];
    }
    win_order[1] = id;
}

void open_window(int id) {
    wins[id].open = true;
    bring_to_front(id);
}

int window_at(int col, int row) {
    for (int k = 1; k >= 0; k--) {
        int id = win_order[k];
        if (wins[id].open && row >= wins[id].row && row < wins[id].row + wins[id].h &&
            col >= wins[id].col && col < wins[id].col + wins[id].w) {
            return id;
        }
    }
    return -1;
}

int taskbar_window_at(int col) {
    int n = 0;
    for (int id = 0; id < 2; id++) {
        if (wins[id].open) {
            int x = 19 + n * 15;
            if (col >= x && col <= x + 13) {
                return id;
            }
            n++;
        }
    }
    return -1;
}

int print_num_at(Terminal& term, int row, int col, unsigned int value, unsigned char color) {
    char text[16];
    number_to_text(value, text);
    print_at(term, row, col, text, color);
    return col + text_length(text);
}

void draw_calc_body(Terminal& term, int r, int c) {
    fill_rect(term, r + 2, c + 2, 1, 24, 0x07);
    char text[16];
    if (calc_error) {
        copy_text(text, "Error");
    } else {
        unsigned int magnitude = calc_cur < 0 ? (unsigned int)(-calc_cur) : (unsigned int)calc_cur;
        char digits[16];
        number_to_text(magnitude, digits);
        int pos = 0;
        if (calc_cur < 0) {
            text[pos] = '-';
            pos++;
        }
        for (int i = 0; digits[i] != 0; i++) {
            text[pos] = digits[i];
            pos++;
        }
        text[pos] = 0;
    }
    print_at(term, r + 2, c + 26 - text_length(text), text, 0x0F);

    const char keys[16] = {'7', '8', '9', '/', '4', '5', '6', '*', '1', '2', '3', '-', '0', 'C', '=', '+'};
    for (int i = 0; i < 4; i++) {
        for (int j = 0; j < 4; j++) {
            char k = keys[i * 4 + j];
            unsigned char color = 0x70;
            if (k == '/' || k == '*' || k == '-' || k == '+') {
                color = 0x71;
            } else if (k == 'C') {
                color = 0x74;
            } else if (k == '=') {
                color = 0x72;
            }
            int br = r + 4 + i * 2;
            int bc = c + 2 + j * 6;
            put_at(term, br, bc, '[', color);
            put_at(term, br, bc + 1, k, color);
            put_at(term, br, bc + 2, ']', color);
        }
    }
    print_at(term, r + 11, c + 2, "Click or type the keys", 0x78);
}

void draw_sysinfo_body(Terminal& term, int r, int c) {
    unsigned int used = 0;
    unsigned int available = 0;
    Block* block = heap_first;
    while (block != 0) {
        if (block->free) {
            available = available + block->size;
        } else {
            used = used + block->size;
        }
        block = block->next;
    }
    int file_count = 0;
    for (int i = 0; i < 16; i++) {
        if (files[i].used) {
            file_count++;
        }
    }
    int end = 0;
    print_at(term, r + 2, c + 3, "System:", 0x70);
    print_at(term, r + 2, c + 14, os_name, 0x70);
    print_at(term, r + 3, c + 3, "Uptime:", 0x70);
    end = print_num_at(term, r + 3, c + 14, ticks / 100, 0x70);
    print_at(term, r + 3, end, " seconds", 0x70);
    print_at(term, r + 4, c + 3, "Heap used:", 0x70);
    end = print_num_at(term, r + 4, c + 14, used, 0x70);
    print_at(term, r + 4, end, " bytes", 0x70);
    print_at(term, r + 5, c + 3, "Heap free:", 0x70);
    end = print_num_at(term, r + 5, c + 14, available, 0x70);
    print_at(term, r + 5, end, " bytes", 0x70);
    print_at(term, r + 6, c + 3, "Files:", 0x70);
    end = print_num_at(term, r + 6, c + 14, file_count, 0x70);
    print_at(term, r + 6, end, " of 16", 0x70);
    print_at(term, r + 7, c + 3, "Data disk:", 0x70);
    print_at(term, r + 7, c + 14, disk_present ? "found" : "not found", 0x70);
    print_at(term, r + 8, c + 3, "Mouse:", 0x70);
    print_at(term, r + 8, c + 14, mouse_present ? "found" : "not found", 0x70);
    print_at(term, r + 9, c + 3, "Theme:", 0x70);
    print_at(term, r + 9, c + 14, theme_names[theme], 0x70);
}

void draw_window(Terminal& term, int id, bool focused) {
    int r = wins[id].row;
    int c = wins[id].col;
    int h = wins[id].h;
    int w = wins[id].w;
    draw_shadow(term, r, c, h, w);
    draw_frame(term, r, c, h, w, 0x70, true);
    unsigned char title_color = focused ? theme_title[theme] : 0x78;
    if (drag_win == id) {
        title_color = 0x4f;
    }
    fill_rect(term, r, c + 1, 1, w - 2, title_color);
    put_at(term, r, c + 2, 0x04, title_color);
    print_at(term, r, c + 4, win_titles[id], title_color);
    print_at(term, r, c + w - 5, "[X]", 0x70);
    if (id == 0) {
        draw_calc_body(term, r, c);
    } else {
        draw_sysinfo_body(term, r, c);
    }
}

const char* dino_px[4] = {
    ".g.GGGG.",
    "gGGGKGGG",
    "GGggggGG",
    ".GWGWGG."
};

unsigned char dino_color(char ch, unsigned char button_bg) {
    if (ch == 'G') {
        return 10;
    }
    if (ch == 'g') {
        return 2;
    }
    if (ch == 'K') {
        return 0;
    }
    if (ch == 'W') {
        return 15;
    }
    return button_bg;
}

void draw_dino(Terminal& term, int row, int col, unsigned char button_bg) {
    for (int pair = 0; pair < 2; pair++) {
        for (int c = 0; c < 8; c++) {
            unsigned char top = dino_color(dino_px[pair * 2][c], button_bg);
            unsigned char bottom = dino_color(dino_px[pair * 2 + 1][c], button_bg);
            unsigned char ch;
            unsigned char attr;
            if (top == bottom) {
                if (top < 8) {
                    ch = ' ';
                    attr = top << 4;
                } else {
                    ch = 0xDB;
                    attr = (button_bg << 4) | top;
                }
            } else if (bottom < 8) {
                ch = 0xDF;
                attr = (bottom << 4) | top;
            } else if (top < 8) {
                ch = 0xDC;
                attr = (top << 4) | bottom;
            } else {
                ch = 0xDF;
                attr = (button_bg << 4) | top;
            }
            put_at(term, row + pair, col + c, ch, attr);
        }
    }
}

void draw_start_button(Terminal& term, bool pressed) {
    unsigned char face = pressed ? 0x0F : 0x70;
    unsigned char button_bg = pressed ? 0 : 7;
    fill_rect(term, 23, 0, 2, 17, face);
    for (int r = 23; r <= 24; r++) {
        put_at(term, r, 0, 0xDD, pressed ? 0x08 : 0x7F);
        put_at(term, r, 16, 0xDE, pressed ? 0x07 : 0x70);
    }
    draw_dino(term, 23, 2, button_bg);
    int name_length = text_length(os_name);
    if (name_length > 5) {
        name_length = 5;
    }
    for (int i = 0; i < name_length; i++) {
        put_at(term, 23, 11 + i, os_name[i], pressed ? 0x08 : 0x78);
    }
    print_at(term, 24, 11, "Start", face);
}

void draw_desktop(Terminal& term, int selected, bool menu_open, int menu_sel) {
    unsigned char desk_color = theme_desk[theme];
    unsigned char bg = desk_color & 0xF0;
    unsigned char accent = theme_title[theme];

    fill_rect(term, 0, 0, 23, 80, desk_color);

    const char* mark[5] = {
        "#   #   #####   #####",
        " # #      #     #",
        "  #       #     ####",
        " # #      #     #",
        "#   #   #####   #####"
    };
    unsigned char mark_color = bg | ((bg >> 4) + 8);
    for (int r = 0; r < 5; r++) {
        for (int c = 0; mark[r][c] != 0; c++) {
            if (mark[r][c] == '#') {
                put_at(term, 14 + r, 52 + c, 0xDB, mark_color);
            }
        }
    }

    for (int i = 0; i < NUM_APPS; i++) {
        int top = i * 4;
        unsigned char art_color = bg | art_fg[i];
        print_at(term, top, 3, art_top[i], art_color);
        print_at(term, top + 1, 3, art_mid[i], art_color);
        unsigned char label_color = (i == selected) ? accent : (bg | 0x0F);
        const char* name = app_names[i];
        print_at(term, top + 2, (11 - text_length(name)) / 2, name, label_color);
    }

    print_at(term, 1, 14, "Click an icon, then double-click it (or press Enter) to open.", bg | 0x0F);
    print_at(term, 2, 14, "Up/Down: choose   S: Start   Tab: switch window   R: restart", bg | 0x0F);
    if (disk_present) {
        print_at(term, 21, 14, "Data disk: found", bg | 0x0F);
    } else {
        print_at(term, 21, 14, "Data disk: not found - notes will not be saved", bg | 0x0E);
    }
    if (mouse_present) {
        print_at(term, 22, 14, "Mouse: found", bg | 0x0F);
    } else {
        print_at(term, 22, 14, "Mouse: not found - use the keyboard", bg | 0x0E);
    }

    fill_rect(term, 23, 0, 2, 80, 0x70);
    draw_start_button(term, menu_open);
    put_at(term, 24, 72, 0x0D, 0x70);

    int button_slot = 0;
    for (int id = 0; id < 2; id++) {
        if (wins[id].open) {
            int x = 19 + button_slot * 15;
            unsigned char button_color = (id == front_window()) ? 0x0F : 0x70;
            fill_rect(term, 23, x, 2, 14, button_color);
            put_at(term, 24, x + 1, 0x04, button_color);
            print_at(term, 24, x + 3, win_titles[id], button_color);
            button_slot++;
        }
    }

    for (int k = 0; k < 2; k++) {
        int id = win_order[k];
        if (wins[id].open) {
            draw_window(term, id, id == front_window());
        }
    }

    if (menu_open) {
        draw_start_menu(term, menu_sel);
    }
    draw_clock();
}

void draw_title_bar(Terminal& term, const char* title, unsigned char color) {
    fill_rect(term, 0, 0, 1, 80, color);
    put_at(term, 0, 1, 0x04, color);
    print_at(term, 0, 3, title, color);
}

void draw_app_screen(Terminal& term, const char* title, const char* hint) {
    term.color = 0x0f;
    term.clear();
    draw_title_bar(term, title, theme_title[theme]);
    fill_rect(term, 24, 0, 1, 80, theme_bar[theme]);
    print_at(term, 24, 1, hint, theme_bar[theme]);
    draw_clock();
    term.row = 2;
    term.col = 0;
    term.update_cursor();
}

void draw_calculator(Terminal& term) {
    draw_app_screen(term, "Calculator", "Type like 12 * 4 and press Enter    Esc: back to the desktop");
    term.print("Examples: 5 + 3    10 - 20    6 * 7    7 / 2\n\n");
}

void run_calculator(Terminal& term) {
    char buffer[80];
    int length = 0;
    draw_calculator(term);

    while (true) {
        term.print("> ");
        length = 0;
        while (true) {
            char c = read_key();
            if (c == 27) {
                return;
            } else if (c == '\n') {
                break;
            } else if (c == '\b') {
                if (length > 0) {
                    length--;
                    term.put_char('\b');
                }
            } else if (c >= 32 && c < 127 && length < 60) {
                buffer[length] = c;
                length++;
                term.put_char(c);
            }
        }
        buffer[length] = 0;
        term.put_char('\n');
        if (length > 0) {
            run_calc(term, buffer);
        }
        if (term.row >= 20) {
            draw_calculator(term);
        }
    }
}

void run_notes(Terminal& term) {
    int selected = 0;
    while (true) {
        int list[16];
        int count = 0;
        for (int i = 0; i < 16; i++) {
            if (files[i].used) {
                list[count] = i;
                count++;
            }
        }
        int total = count + 1;
        if (selected >= total) {
            selected = total - 1;
        }

        draw_app_screen(term, "Notes", "Up/Down: choose    Enter: open    Esc: back to the desktop");
        hide_cursor();
        print_at(term, 2, 4, "Pick a note to edit, or start a new one:", 0x0f);
        for (int i = 0; i < total; i++) {
            unsigned char color = (i == selected) ? 0x2f : 0x70;
            fill_rect(term, 4 + i, 4, 1, 40, color);
            if (i < count) {
                print_at(term, 4 + i, 6, files[list[i]].name, color);
                char size_text[16];
                number_to_text(files[list[i]].size, size_text);
                print_at(term, 4 + i, 26, size_text, color);
                print_at(term, 4 + i, 27 + text_length(size_text), "bytes", color);
            } else {
                print_at(term, 4 + i, 6, "+ New note", color);
            }
        }
        if (disk_present) {
            print_at(term, 22, 4, "Notes are saved to the data disk automatically.", 0x0b);
        } else {
            print_at(term, 22, 4, "No data disk: notes will be lost when you close QEMU.", 0x0e);
        }

        char c = read_key();
        if (c == 27) {
            return;
        } else if (c == 1 || c == 3) {
            if (selected > 0) {
                selected--;
            }
        } else if (c == 2 || c == 4) {
            if (selected < total - 1) {
                selected++;
            }
        } else if (c == '\n') {
            char name[16];
            bool is_new = (selected == count);
            if (is_new) {
                for (int n = 1; n < 100; n++) {
                    name[0] = 'n';
                    name[1] = 'o';
                    name[2] = 't';
                    name[3] = 'e';
                    int len = 4;
                    if (n >= 10) {
                        name[len] = '0' + n / 10;
                        len++;
                    }
                    name[len] = '0' + n % 10;
                    len++;
                    name[len] = 0;
                    if (find_file(name) == -1) {
                        break;
                    }
                }
            } else {
                copy_text(name, files[list[selected]].name);
            }

            show_cursor(term);
            run_edit(term, name);
            hide_cursor();

            if (is_new) {
                int slot = find_file(name);
                if (slot != -1 && files[slot].size == 0) {
                    if (files[slot].data != 0) {
                        kfree(files[slot].data);
                    }
                    files[slot].data = 0;
                    files[slot].used = false;
                }
            }
            if (disk_present) {
                disk_save(term);
            }
        }
    }
}

const int NUM_COMMANDS = 52;
const char* command_names[NUM_COMMANDS] = {
    "help", "clear", "about", "hi", "credits", "uptime", "ticks", "green", "echo",
    "mem", "alloc", "free", "memtest", "history", "calc", "ls", "touch", "write",
    "append", "edit", "cat", "rm", "save", "load", "disk", "programs", "run",
    "tasks", "spawn", "kill", "beep", "tune", "sound", "mouse", "reboot",
    "cp", "mv", "find", "wc", "cryptotest", "security", "lock", "unlock", "passwd", "driveenc", "install", "net", "ping", "nslookup", "httpget", "netlog", "netblock"
};

void print_prompt(Terminal& term);                  // (below, next to run_shell)
void tab_complete(Terminal& term, char* buffer, int& length) {
    buffer[length] = 0;
    int word_start = 0;
    for (int i = 0; i < length; i++) {
        if (buffer[i] == ' ') {
            word_start = i + 1;
        }
    }
    const char* prefix = buffer + word_start;
    int prefix_len = length - word_start;

    const char* matches[48];
    int match_count = 0;
    if (word_start == 0) {
        for (int i = 0; i < NUM_COMMANDS; i++) {
            if (starts_with(command_names[i], prefix)) {
                matches[match_count] = command_names[i];
                match_count++;
            }
        }
    } else if (starts_with(buffer, "run ")) {
        for (int i = 0; i < 6; i++) {
            if (program_names[i] != 0 && starts_with(program_names[i], prefix)) {
                matches[match_count] = program_names[i];
                match_count++;
            }
        }
    } else {
        for (int i = 0; i < 16; i++) {
            if (files[i].used && starts_with(files[i].name, prefix)) {
                matches[match_count] = files[i].name;
                match_count++;
            }
        }
    }

    if (match_count == 0) {
        beep(300, 3);
        return;
    }

    int common = text_length(matches[0]);
    for (int m = 1; m < match_count; m++) {
        int k = 0;
        while (k < common && matches[m][k] == matches[0][k]) {
            k++;
        }
        common = k;
    }

    bool added = false;
    while (prefix_len < common && length < 78) {
        buffer[length] = matches[0][prefix_len];
        term.put_char(buffer[length]);
        length++;
        prefix_len++;
        added = true;
    }
    buffer[length] = 0;

    if (match_count == 1) {
        if (length > 0 && length < 78 && buffer[length - 1] != ' ') {
            buffer[length] = ' ';
            term.put_char(' ');
            length++;
            buffer[length] = 0;
        }
    } else if (!added) {
        term.put_char('\n');
        for (int m = 0; m < match_count; m++) {
            term.print(matches[m]);
            term.print("  ");
        }
        term.put_char('\n');
        print_prompt(term);
        for (int i = 0; i < length; i++) {
            term.put_char(buffer[i]);
        }
    }
}

// The Terminal prompt in colour: "aie" in green, "@xie" in grey, "> " in cyan. Then back to white for what you type.
void print_prompt(Terminal& term) {
    term.color = 0x0a; term.print("aie");
    term.color = 0x08; term.print("@xie");
    term.color = 0x0b; term.print("> ");
    term.color = 0x0f;
}
void run_shell(Terminal& term) {
    term.color = 0x0f;
    term.clear();
    show_cursor(term);
    term.print("XIE Terminal - help for commands, Tab completes, Esc returns to the desktop.\n\n");
    print_prompt(term);

    char buffer[80];
    int length = 0;

    while (true) {
        char c = read_key();

        if (c == 27) {
            return;
        } else if (c == '\t') {
            tab_complete(term, buffer, length);
        } else if (c == '\n') {
            term.put_char('\n');
            buffer[length] = 0;
            save_history(buffer);
            history_pos = history_count;
            run_command(term, buffer);
            length = 0;
            print_prompt(term);
        } else if (c == 1) {
            if (history_pos > 0) {
                history_pos--;
                replace_line(term, buffer, length, history[history_pos]);
            }
        } else if (c == 2) {
            if (history_pos < history_count) {
                history_pos++;
                if (history_pos == history_count) {
                    replace_line(term, buffer, length, "");
                } else {
                    replace_line(term, buffer, length, history[history_pos]);
                }
            }
        } else if (c == '\b') {
            if (length > 0) {
                length--;
                term.put_char('\b');
            }
        } else if (c >= 32 && c < 127 && length < 78) {
            buffer[length] = c;
            length++;
            term.put_char(c);
        }
    }
}

const int SNAKE_W = 36;
const int SNAKE_H = 21;
unsigned char snake_x[400];
unsigned char snake_y[400];
unsigned int random_state = 12345;

const char* speed_names[4] = {"Slow", "Normal", "Fast", "Insane"};
int speed_intervals[4] = {16, 12, 8, 5};
const char* color_names[5] = {"Green", "Yellow", "Cyan", "Pink", "White"};
unsigned char head_colors[5] = {0x0a, 0x0e, 0x0b, 0x0d, 0x0f};
unsigned char body_colors[5] = {0x02, 0x06, 0x03, 0x05, 0x07};
int snake_speed = 1;
int snake_color = 0;
int snake_best = 0;

unsigned int random_next() {
    random_state = random_state * 1103515245 + 12345;
    return (random_state >> 16) & 0x7FFF;
}

void snake_draw_cell(Terminal& term, int x, int y, unsigned char ch, unsigned char color) {
    put_at(term, 2 + y, 4 + x * 2, ch, color);
    put_at(term, 2 + y, 5 + x * 2, ch, color);
}

void snake_show_score(Terminal& term, int score) {
    fill_rect(term, 0, 20, 1, 20, theme_title[theme]);
    print_at(term, 0, 20, "Score: ", theme_title[theme]);
    char text[16];
    number_to_text(score, text);
    print_at(term, 0, 27, text, theme_title[theme]);
}

void snake_place_food(int& food_x, int& food_y, int length) {
    while (true) {
        food_x = random_next() % SNAKE_W;
        food_y = random_next() % SNAKE_H;
        bool on_snake = false;
        for (int i = 0; i < length; i++) {
            if (snake_x[i] == food_x && snake_y[i] == food_y) {
                on_snake = true;
            }
        }
        if (!on_snake) {
            return;
        }
    }
}

bool snake_menu(Terminal& term) {
    int selected = 0;
    while (true) {
        draw_app_screen(term, "Snake", "Up/Down: choose    Left/Right: change    Enter: select    Esc: back");
        hide_cursor();

        print_at(term, 3, 35, "S N A K E", 0x0a);
        print_at(term, 4, 24, "Choose your settings, then start", 0x08);

        for (int i = 0; i < 4; i++) {
            unsigned char color = (i == selected) ? 0x2f : 0x70;
            int row = 7 + i * 2;
            fill_rect(term, row, 20, 1, 40, color);

            if (i == 0) {
                print_at(term, row, 23, "Speed", color);
                print_at(term, row, 34, "<", color);
                print_at(term, row, 36, speed_names[snake_speed], color);
                print_at(term, row, 45, ">", color);
            } else if (i == 1) {
                print_at(term, row, 23, "Snake color", color);
                print_at(term, row, 34, "<", color);
                print_at(term, row, 36, color_names[snake_color], color);
                print_at(term, row, 45, ">", color);
                put_at(term, row, 48, 0xDB, head_colors[snake_color]);
                put_at(term, row, 49, 0xDB, head_colors[snake_color]);
                for (int k = 50; k < 54; k++) {
                    put_at(term, row, k, 0xDB, body_colors[snake_color]);
                }
            } else if (i == 2) {
                print_at(term, row, 23, "Start game", color);
            } else {
                print_at(term, row, 23, "Back to desktop", color);
            }
        }

        print_at(term, 16, 30, "Best this session: ", 0x0b);
        char best_text[16];
        number_to_text(snake_best, best_text);
        print_at(term, 16, 49, best_text, 0x0b);

        char c = read_key();
        if (c == 27) {
            return false;
        } else if (c == 1) {
            if (selected > 0) {
                selected--;
                beep(1000, 2);
            }
        } else if (c == 2) {
            if (selected < 3) {
                selected++;
                beep(1000, 2);
            }
        } else if (c == 3) {
            if (selected == 0) {
                snake_speed = (snake_speed + 3) % 4;
                beep(900, 2);
            } else if (selected == 1) {
                snake_color = (snake_color + 4) % 5;
                beep(900, 2);
            }
        } else if (c == 4) {
            if (selected == 0) {
                snake_speed = (snake_speed + 1) % 4;
                beep(900, 2);
            } else if (selected == 1) {
                snake_color = (snake_color + 1) % 5;
                beep(900, 2);
            }
        } else if (c == '\n') {
            if (selected == 0) {
                snake_speed = (snake_speed + 1) % 4;
                beep(900, 2);
            } else if (selected == 1) {
                snake_color = (snake_color + 1) % 5;
                beep(900, 2);
            } else if (selected == 2) {
                beep(1400, 4);
                return true;
            } else {
                return false;
            }
        }
    }
}

void snake_play(Terminal& term) {
    unsigned char head_color = head_colors[snake_color];
    unsigned char body_color = body_colors[snake_color];

    while (true) {
        draw_app_screen(term, "Snake", "Arrows: steer    Esc: back to the menu");
        hide_cursor();

        for (int c = 3; c <= 76; c++) {
            put_at(term, 1, c, 0xDB, 0x09);
            put_at(term, 23, c, 0xDB, 0x09);
        }
        for (int r = 1; r <= 23; r++) {
            put_at(term, r, 3, 0xDB, 0x09);
            put_at(term, r, 76, 0xDB, 0x09);
        }

        int length = 3;
        for (int i = 0; i < length; i++) {
            snake_x[i] = 18 - i;
            snake_y[i] = 10;
        }
        int dx = 1;
        int dy = 0;
        int score = 0;
        bool alive = true;
        bool turned = false;
        int food_x = 0;
        int food_y = 0;
        random_state = ticks + 7;
        snake_place_food(food_x, food_y, length);

        for (int i = 0; i < length; i++) {
            snake_draw_cell(term, snake_x[i], snake_y[i], 0xDB, i == 0 ? head_color : body_color);
        }
        snake_draw_cell(term, food_x, food_y, 0x04, 0x0c);
        snake_show_score(term, score);

        if (co_current >= 0) {
            co_flush_keys();
        } else {
            asm volatile ("cli");
            key_tail = key_head;
            asm volatile ("sti");
        }

        unsigned int last_move = ticks;

        while (alive) {
            char c = poll_key();
            while (c != 0) {
                if (c == 27) {
                    return;
                }
                if (!turned) {
                    if (c == 1 && dy == 0) {
                        dx = 0;
                        dy = -1;
                        turned = true;
                    } else if (c == 2 && dy == 0) {
                        dx = 0;
                        dy = 1;
                        turned = true;
                    } else if (c == 3 && dx == 0) {
                        dx = -1;
                        dy = 0;
                        turned = true;
                    } else if (c == 4 && dx == 0) {
                        dx = 1;
                        dy = 0;
                        turned = true;
                    }
                }
                c = poll_key();
            }

            int interval = speed_intervals[snake_speed] - score / 2;
            if (interval < 3) {
                interval = 3;
            }

            if (ticks - last_move >= (unsigned int)interval) {
                last_move = ticks;
                turned = false;

                int new_x = snake_x[0] + dx;
                int new_y = snake_y[0] + dy;

                if (new_x < 0 || new_x >= SNAKE_W || new_y < 0 || new_y >= SNAKE_H) {
                    alive = false;
                } else {
                    bool eat = (new_x == food_x && new_y == food_y);
                    bool extend = eat && length < 399;
                    int check = extend ? length : length - 1;
                    for (int i = 0; i < check; i++) {
                        if (snake_x[i] == new_x && snake_y[i] == new_y) {
                            alive = false;
                        }
                    }
                    if (alive) {
                        if (extend) {
                            length++;
                        } else {
                            snake_draw_cell(term, snake_x[length - 1], snake_y[length - 1], ' ', 0x00);
                        }
                        for (int i = length - 1; i > 0; i--) {
                            snake_x[i] = snake_x[i - 1];
                            snake_y[i] = snake_y[i - 1];
                        }
                        snake_x[0] = new_x;
                        snake_y[0] = new_y;
                        snake_draw_cell(term, snake_x[0], snake_y[0], 0xDB, head_color);
                        snake_draw_cell(term, snake_x[1], snake_y[1], 0xDB, body_color);
                        if (eat) {
                            score++;
                            beep(880, 5);
                            snake_place_food(food_x, food_y, length);
                            snake_draw_cell(term, food_x, food_y, 0x04, 0x0c);
                            snake_show_score(term, score);
                        }
                    }
                }
            }
            if (co_current >= 0) {
                co_idle();
            } else {
                if (gfx_text_active) {
                    gfx_text_pump();
                }
                asm volatile ("hlt");
            }
        }

        beep(130, 40);

        if (score > snake_best) {
            snake_best = score;
        }

        fill_rect(term, 10, 22, 5, 36, 0x4f);
        print_at(term, 11, 31, "G A M E   O V E R", 0x4f);
        print_at(term, 12, 27, "Score: ", 0x4f);
        char score_text[16];
        number_to_text(score, score_text);
        print_at(term, 12, 34, score_text, 0x4f);
        print_at(term, 12, 41, "Best: ", 0x4f);
        char best_text[16];
        number_to_text(snake_best, best_text);
        print_at(term, 12, 47, best_text, 0x4f);
        print_at(term, 13, 24, "Enter: again    Esc: menu", 0x4f);

        while (true) {
            char c = read_key();
            if (c == 27) {
                return;
            }
            if (c == '\n') {
                break;
            }
        }
    }
}

void run_snake(Terminal& term) {
    while (true) {
        if (!snake_menu(term)) {
            return;
        }
        snake_play(term);
    }
}

int pointer_row = -1;
int pointer_col = -1;
unsigned char pointer_saved = 0;

void pointer_update(Terminal& term) {
    int col = text_col();
    int row = text_row();
    if (row == pointer_row && col == pointer_col) {
        return;
    }
    if (gfx_text_active) {
        pointer_row = row;
        pointer_col = col;
        return;
    }
    if (pointer_row >= 0) {
        int old_index = pointer_row * 80 + pointer_col;
        term.screen[old_index] = (pointer_saved << 8) | (term.screen[old_index] & 0xFF);
    }
    int index = row * 80 + col;
    unsigned short cell = term.screen[index];
    pointer_saved = cell >> 8;
    term.screen[index] = (0x4f << 8) | (cell & 0xFF);
    pointer_row = row;
    pointer_col = col;
}

bool prompt_name(Terminal& term, const char* label, char* out) {
    int length = 0;
    out[0] = 0;
    while (true) {
        fill_rect(term, 22, 0, 1, 80, 0x1f);
        print_at(term, 22, 2, label, 0x1f);
        int start = 2 + text_length(label);
        print_at(term, 22, start, out, 0x1f);
        put_at(term, 22, start + length, '_', 0x1f);
        fill_rect(term, 23, 0, 1, 80, 0x00);
        print_at(term, 23, 2, "Type a name (no spaces, up to 15 letters)   Enter: ok   Esc: cancel", 0x08);

        char c = read_key();
        if (c == 27) {
            return false;
        } else if (c == '\n') {
            return length > 0;
        } else if (c == '\b') {
            if (length > 0) {
                length--;
                out[length] = 0;
            }
        } else if (c > 32 && c < 127 && length < 15) {
            out[length] = c;
            length++;
            out[length] = 0;
        }
    }
}

bool prompt_text(Terminal& term, const char* label, char* out) {
    int length = 0;
    out[0] = 0;
    while (true) {
        fill_rect(term, 22, 0, 1, 80, 0x1f);
        print_at(term, 22, 2, label, 0x1f);
        int start = 2 + text_length(label);
        print_at(term, 22, start, out, 0x1f);
        put_at(term, 22, start + length, '_', 0x1f);
        fill_rect(term, 23, 0, 1, 80, 0x00);
        print_at(term, 23, 2, "Type up to 15 characters   Enter: ok   Esc: cancel", 0x08);

        char c = read_key();
        if (c == 27) {
            return false;
        } else if (c == '\n') {
            return length > 0;
        } else if (c == '\b') {
            if (length > 0) {
                length--;
                out[length] = 0;
            }
        } else if (c >= 32 && c < 127 && length < 15) {
            out[length] = c;
            length++;
            out[length] = 0;
        }
    }
}

bool confirm_box(Terminal& term, const char* message) {
    fill_rect(term, 22, 0, 1, 80, 0x4f);
    print_at(term, 22, 2, message, 0x4f);
    while (true) {
        char c = read_key();
        if (c == 'y' || c == 'Y') {
            return true;
        }
        if (c == 'n' || c == 'N' || c == 27 || c == '\n') {
            return false;
        }
    }
}

void files_open(Terminal& term, int slot) {
    char name[16];
    copy_text(name, files[slot].name);
    show_cursor(term);
    run_edit(term, name);
    hide_cursor();
    if (disk_present) {
        disk_save(term);
    }
}

void run_files(Terminal& term) {
    int selected = 0;
    int focus_slot = -1;
    const char* status = "";

    while (true) {
        int list[16];
        int count = 0;
        for (int i = 0; i < 16; i++) {
            if (files[i].used) {
                list[count] = i;
                count++;
            }
        }
        if (focus_slot != -1) {
            for (int i = 0; i < count; i++) {
                if (list[i] == focus_slot) {
                    selected = i;
                }
            }
            focus_slot = -1;
        }
        if (selected >= count) {
            selected = count - 1;
        }
        if (selected < 0) {
            selected = 0;
        }

        draw_app_screen(term, "Files", "Enter: open   N: new   R: rename   C: copy   D: delete   Esc: back");
        hide_cursor();
        pointer_row = -1;
        pointer_col = -1;

        print_at(term, 2, 4, "Name", 0x0b);
        print_at(term, 2, 24, "Size", 0x0b);
        if (count == 0) {
            print_at(term, 4, 4, "No files yet. Press N to make one.", 0x0e);
        }
        for (int i = 0; i < count; i++) {
            int row = 3 + i;
            unsigned char color = (i == selected) ? 0x2f : 0x70;
            fill_rect(term, row, 2, 1, 40, color);
            print_at(term, row, 4, files[list[i]].name, color);
            char size_text[16];
            number_to_text(files[list[i]].size, size_text);
            print_at(term, row, 24, size_text, color);
            print_at(term, row, 25 + text_length(size_text), "bytes", color);
        }
        char count_text[16];
        number_to_text(count, count_text);
        print_at(term, 20, 4, "Files: ", 0x0b);
        print_at(term, 20, 11, count_text, 0x0b);
        print_at(term, 20, 11 + text_length(count_text), " of 16", 0x0b);
        unsigned int total_size = 0;
        for (int i = 0; i < count; i++) {
            total_size = total_size + files[list[i]].size;
        }
        char total_text[16];
        number_to_text(total_size, total_text);
        print_at(term, 20, 30, "Total: ", 0x0b);
        print_at(term, 20, 37, total_text, 0x0b);
        print_at(term, 20, 37 + text_length(total_text), " bytes", 0x0b);
        print_at(term, 21, 4, status, 0x0e);

        mouse_moved = false;
        mouse_clicked = false;
        bool redraw = false;

        while (!redraw) {
            if (mouse_present) {
                pointer_update(term);
            }
            mouse_listening = mouse_present;
            char c = read_key();
            mouse_listening = false;

            if (c == 6) {
                continue;
            }
            status = "";

            if (c == 27) {
                return;
            } else if (c == 5) {
                int col = text_col();
                int index = text_row() - 3;
                if (col >= 2 && col < 42 && index >= 0 && index < count) {
                    if (index == selected) {
                        files_open(term, list[selected]);
                    } else {
                        selected = index;
                        beep(1000, 2);
                    }
                    redraw = true;
                }
            } else if (c == 1) {
                if (selected > 0) {
                    selected--;
                    beep(1000, 2);
                }
                redraw = true;
            } else if (c == 2) {
                if (selected < count - 1) {
                    selected++;
                    beep(1000, 2);
                }
                redraw = true;
            } else if (c == '\n') {
                if (count > 0) {
                    files_open(term, list[selected]);
                    redraw = true;
                }
            } else if (c == 'n' || c == 'N') {
                char name[16];
                if (prompt_name(term, "New file name: ", name)) {
                    if (!valid_name(name)) {
                        status = "That name is not allowed.";
                    } else if (find_file(name) != -1) {
                        status = "A file with that name already exists.";
                    } else {
                        int slot = create_file(name);
                        if (slot == -1) {
                            status = "No free file slots (max 16).";
                        } else {
                            focus_slot = slot;
                            status = "File created. Press Enter to write in it.";
                            if (disk_present) {
                                disk_save(term);
                            }
                        }
                    }
                }
                redraw = true;
            } else if (c == 'r' || c == 'R') {
                if (count > 0) {
                    int slot = list[selected];
                    char name[16];
                    if (prompt_name(term, "Rename to: ", name)) {
                        if (find_file(name) != -1) {
                            status = "A file with that name already exists.";
                        } else {
                            copy_text(files[slot].name, name);
                            focus_slot = slot;
                            status = "Renamed.";
                            if (disk_present) {
                                disk_save(term);
                            }
                        }
                    }
                    redraw = true;
                }
            } else if (c == 'c' || c == 'C') {
                if (count > 0) {
                    int source = list[selected];
                    char name[16];
                    if (prompt_name(term, "Copy as: ", name)) {
                        if (find_file(name) != -1) {
                            status = "A file with that name already exists.";
                        } else {
                            int slot = create_file(name);
                            if (slot == -1) {
                                status = "No free file slots (max 16).";
                            } else {
                                unsigned int size = files[source].size;
                                bool ok = true;
                                if (size > 0) {
                                    char* data = (char*)kmalloc(size + 1);
                                    if (data == 0) {
                                        ok = false;
                                    } else {
                                        for (unsigned int k = 0; k < size; k++) {
                                            data[k] = files[source].data[k];
                                        }
                                        data[size] = 0;
                                        files[slot].data = data;
                                        files[slot].size = size;
                                    }
                                }
                                if (ok) {
                                    focus_slot = slot;
                                    status = "Copied.";
                                    if (disk_present) {
                                        disk_save(term);
                                    }
                                } else {
                                    files[slot].used = false;
                                    status = "Out of memory.";
                                }
                            }
                        }
                    }
                    redraw = true;
                }
            } else if (c == 'd' || c == 'D') {
                if (count > 0) {
                    int slot = list[selected];
                    char message[48];
                    int m = 0;
                    const char* prefix = "Delete ";
                    while (prefix[m] != 0) {
                        message[m] = prefix[m];
                        m++;
                    }
                    int n = 0;
                    while (files[slot].name[n] != 0) {
                        message[m] = files[slot].name[n];
                        m++;
                        n++;
                    }
                    const char* suffix = "?  Y = yes, N = no";
                    int s = 0;
                    while (suffix[s] != 0) {
                        message[m] = suffix[s];
                        m++;
                        s++;
                    }
                    message[m] = 0;

                    if (confirm_box(term, message)) {
                        if (files[slot].data != 0) {
                            kfree(files[slot].data);
                        }
                        files[slot].data = 0;
                        files[slot].size = 0;
                        files[slot].used = false;
                        status = "Deleted.";
                        if (disk_present) {
                            disk_save(term);
                        }
                    }
                    redraw = true;
                }
            }
        }
    }
}

void run_settings(Terminal& term) {
    int selected = 0;
    while (true) {
        draw_app_screen(term, "Settings", "Up/Down: choose   Left/Right: change   Enter: select   Esc: back");
        hide_cursor();
        print_at(term, 3, 33, "S E T T I N G S", 0x0e);

        for (int i = 0; i < 5; i++) {
            unsigned char color = (i == selected) ? 0x2f : 0x70;
            int row = 6 + i * 2;
            fill_rect(term, row, 16, 1, 48, color);

            if (i == 0) {
                print_at(term, row, 19, "Theme", color);
                print_at(term, row, 34, "<", color);
                print_at(term, row, 36, theme_names[theme], color);
                print_at(term, row, 46, ">", color);
                for (int k = 50; k < 54; k++) {
                    put_at(term, row, k, ' ', theme_title[theme]);
                }
            } else if (i == 1) {
                print_at(term, row, 19, "OS name", color);
                print_at(term, row, 36, os_name, color);
                print_at(term, row, 55, "[edit]", color);
            } else if (i == 2) {
                print_at(term, row, 19, "Sound", color);
                print_at(term, row, 34, "<", color);
                print_at(term, row, 36, sound_enabled ? "On" : "Off", color);
                print_at(term, row, 46, ">", color);
            } else if (i == 3) {
                print_at(term, row, 19, "Pointer speed", color);
                print_at(term, row, 34, "<", color);
                print_at(term, row, 36, speed_label[pointer_speed], color);
                print_at(term, row, 46, ">", color);
            } else {
                print_at(term, row, 19, "Back to desktop", color);
            }
        }

        if (disk_present) {
            print_at(term, 18, 16, "Settings are saved automatically to the data disk.", 0x0b);
        } else {
            print_at(term, 18, 16, "No data disk: settings will not be remembered.", 0x0e);
        }

        char c = read_key();
        if (c == 27) {
            return;
        } else if (c == 1) {
            if (selected > 0) {
                selected--;
                beep(1000, 2);
            }
        } else if (c == 2) {
            if (selected < 4) {
                selected++;
                beep(1000, 2);
            }
        } else if (c == 3) {
            if (selected == 0 || selected == 2 || selected == 3) {
                settings_adjust(selected, -1);
            }
        } else if (c == 4) {
            if (selected == 0 || selected == 2 || selected == 3) {
                settings_adjust(selected, 1);
            }
        } else if (c == '\n') {
            if (selected == 1) {
                char name[16];
                if (prompt_text(term, "OS name: ", name)) {
                    copy_text(os_name, name);
                    if (disk_present) {
                        settings_save();
                    }
                    beep(900, 2);
                }
            } else if (selected == 4) {
                return;
            } else {
                settings_adjust(selected, 1);
            }
        }
    }
}

int icon_at(int col, int row) {
    if (col < 0 || col > 10) {
        return -1;
    }
    for (int i = 0; i < NUM_APPS; i++) {
        int top = i * 4;
        if (row >= top && row <= top + 2) {
            return i;
        }
    }
    return -1;
}

// ---- glue for gfx_task.cpp: text apps running as windows (coroutines) ----
extern "C" void kt_term_init(void* term, void* screen) {
    Terminal* t = (Terminal*)term;
    t->screen = (volatile unsigned short*)screen;
    t->color = 0x0f;
    t->clear();
}

// app index: 0 Notes, 1 Files, 2 Terminal, 3 Snake, 4 Settings
extern "C" void kt_run_app(int app, void* term) {
    Terminal& t = *(Terminal*)term;
    if (app == 0) {
        run_notes(t);
    } else if (app == 1) {
        run_files(t);
    } else if (app == 2) {
        run_shell(t);
    } else if (app == 3) {
        run_snake(t);
    } else {
        run_settings(t);
    }
}

// the window is going away: stop background tasks (spawn) that still draw on its screen
extern "C" void kt_cleanup(void* shadow) {
    if (shadow == 0) {
        return;
    }
    if (g_user_running && shadow == g_user_shadow) {     // the window of a running program was closed: stop it
        g_user_running = false;
        paging_off();
    }
    for (int i = 1; i < 4; i++) {
        if (tasks[i].used && (void*)tasks[i].screen == shadow) {
            asm volatile ("cli");
            tasks[i].used = false;
            asm volatile ("sti");
            if (tasks[i].stack != 0) {
                kfree(tasks[i].stack);
                tasks[i].stack = 0;
            }
        }
    }
}

void open_app(Terminal& term, int app) {
    clock_row = 0;
    beep(1400, 4);
    if (app == 0) {
        run_notes(term);
    } else if (app == 1) {
        run_files(term);
    } else if (app == 2) {
        run_calculator(term);
    } else if (app == 3) {
        run_shell(term);
    } else if (app == 4) {
        run_snake(term);
    } else {
        run_settings(term);
    }
}

void run_desktop(Terminal& term) {
    int selected = 0;
    bool menu_open = false;
    int menu_sel = 0;
    unsigned int last_click_tick = 0;
    int last_click_icon = -1;
    int grab_row = 0;
    int grab_col = 0;
    while (true) {
        hide_cursor();
        pointer_row = -1;
        pointer_col = -1;
        clock_row = 24;
        draw_desktop(term, selected, menu_open, menu_sel);
        mouse_moved = false;
        mouse_clicked = false;
        bool redraw = false;

        while (!redraw) {
            if (mouse_present) {
                pointer_update(term);
            }
            mouse_listening = mouse_present;
            wake_on_second = wins[1].open;
            char c = read_key();
            wake_on_second = false;
            mouse_listening = false;

            int front = front_window();
            int action = -1;

            if (c == 7) {
                redraw = true;
            } else if (c == 6) {
                if (drag_win != -1) {
                    int new_row = text_row() - grab_row;
                    int new_col = text_col() - grab_col;
                    int max_row = 23 - wins[drag_win].h;
                    int max_col = 79 - wins[drag_win].w;
                    if (new_row < 1) {
                        new_row = 1;
                    }
                    if (new_row > max_row) {
                        new_row = max_row;
                    }
                    if (new_col < 0) {
                        new_col = 0;
                    }
                    if (new_col > max_col) {
                        new_col = max_col;
                    }
                    if (new_row != wins[drag_win].row || new_col != wins[drag_win].col) {
                        wins[drag_win].row = new_row;
                        wins[drag_win].col = new_col;
                        redraw = true;
                    }
                } else if (menu_open) {
                    int item = menu_item_at(text_col(), text_row());
                    if (item != -1 && item != menu_sel) {
                        menu_sel = item;
                        redraw = true;
                    }
                }
            } else if (c == 5) {
                int col = text_col();
                int row = text_row();
                if (drag_win != -1) {
                    drag_win = -1;
                    beep(800, 2);
                    redraw = true;
                } else if (row >= 23) {
                    if (col <= 16) {
                        menu_open = !menu_open;
                        menu_sel = 0;
                        beep(1000, 2);
                    } else {
                        menu_open = false;
                        int tab = taskbar_window_at(col);
                        if (tab != -1) {
                            bring_to_front(tab);
                            beep(1000, 2);
                        }
                    }
                    redraw = true;
                } else if (menu_open) {
                    int item = menu_item_at(col, row);
                    menu_open = false;
                    redraw = true;
                    if (item != -1) {
                        action = item;
                    }
                } else {
                    int hit = window_at(col, row);
                    if (hit != -1) {
                        bring_to_front(hit);
                        redraw = true;
                        if (row == wins[hit].row) {
                            if (col >= wins[hit].col + wins[hit].w - 5 && col <= wins[hit].col + wins[hit].w - 3) {
                                wins[hit].open = false;
                                beep(700, 2);
                            } else {
                                drag_win = hit;
                                grab_row = row - wins[hit].row;
                                grab_col = col - wins[hit].col;
                                beep(900, 2);
                            }
                        } else if (hit == 0) {
                            char key = calc_button_at(col, row, wins[0].col, wins[0].row);
                            if (key != 0) {
                                calc_press(key);
                                beep(1200, 1);
                            }
                        }
                    } else {
                        int icon = icon_at(col, row);
                        if (icon != -1) {
                            if (icon == last_click_icon && ticks - last_click_tick < 50) {
                                last_click_icon = -1;
                                action = icon;
                            } else {
                                selected = icon;
                                last_click_icon = icon;
                                last_click_tick = ticks;
                                beep(1000, 2);
                            }
                            redraw = true;
                        }
                    }
                }
            } else if (menu_open) {
                if (c == 27 || c == 's' || c == 'S') {
                    menu_open = false;
                    redraw = true;
                } else if (c == 1 || c == 3) {
                    menu_sel = (menu_sel + 8) % 9;
                    beep(1000, 2);
                    redraw = true;
                } else if (c == 2 || c == 4) {
                    menu_sel = (menu_sel + 1) % 9;
                    beep(1000, 2);
                    redraw = true;
                } else if (c == '\n') {
                    menu_open = false;
                    action = menu_sel;
                    redraw = true;
                }
            } else if (drag_win != -1 && c == 27) {
                drag_win = -1;
                redraw = true;
            } else if (front != -1 && c == 27) {
                wins[front].open = false;
                beep(700, 2);
                redraw = true;
            } else if (front != -1 && c == '\t') {
                for (int k = 0; k < 2; k++) {
                    if (wins[win_order[k]].open) {
                        bring_to_front(win_order[k]);
                        break;
                    }
                }
                beep(1000, 2);
                redraw = true;
            } else if (front != -1 && c >= 1 && c <= 4) {
                int new_row = wins[front].row;
                int new_col = wins[front].col;
                if (c == 1) {
                    new_row--;
                } else if (c == 2) {
                    new_row++;
                } else if (c == 3) {
                    new_col = new_col - 2;
                } else {
                    new_col = new_col + 2;
                }
                if (new_row < 1) {
                    new_row = 1;
                }
                if (new_row > 23 - wins[front].h) {
                    new_row = 23 - wins[front].h;
                }
                if (new_col < 0) {
                    new_col = 0;
                }
                if (new_col > 79 - wins[front].w) {
                    new_col = 79 - wins[front].w;
                }
                wins[front].row = new_row;
                wins[front].col = new_col;
                redraw = true;
            } else if (front == 0 && is_calc_key(c)) {
                calc_press(c);
                redraw = true;
            } else if (c == 's' || c == 'S' || c == '\t') {
                menu_open = true;
                menu_sel = 0;
                beep(1000, 2);
                redraw = true;
            } else if (c == 'r' || c == 'R') {
                restart_system(term);
            } else if (c == 1 || c == 3) {
                selected = (selected + NUM_APPS - 1) % NUM_APPS;
                beep(1000, 2);
                redraw = true;
            } else if (c == 2 || c == 4) {
                selected = (selected + 1) % NUM_APPS;
                beep(1000, 2);
                redraw = true;
            } else if (c == '\n') {
                action = selected;
                redraw = true;
            }

            if (action != -1) {
                if (action == 2) {
                    open_window(0);
                    beep(1400, 4);
                } else if (action == 6) {
                    open_window(1);
                    beep(1400, 4);
                } else if (action <= 5) {
                    selected = action;
                    open_app(term, action);
                } else if (action == 7) {
                    restart_system(term);
                } else {
                    shut_down(term);
                }
                redraw = true;
            }
        }
    }
}

const char* logo_rows[5] = {
    "#   #   #####   #####",
    " # #      #     #",
    "  #       #     ####",
    " # #      #     #",
    "#   #   #####   #####"
};

void draw_logo(Terminal& term, unsigned char color) {
    for (int r = 0; r < 5; r++) {
        for (int c = 0; logo_rows[r][c] != 0; c++) {
            if (logo_rows[r][c] == '#') {
                put_at(term, 6 + r, 29 + c, 0xDB, color);
            }
        }
    }
}

bool boot_wait(unsigned int hundredths) {
    unsigned int start = ticks;
    while (ticks - start < hundredths) {
        if (key_head != key_tail) {
            return true;
        }
        if (gfx_text_active) {
            gfx_text_pump();
        }
        asm volatile ("hlt");
    }
    return false;
}

void draw_status(Terminal& term, const char* text) {
    fill_rect(term, 18, 0, 1, 80, 0x00);
    print_at(term, 18, (80 - text_length(text)) / 2, text, 0x07);
}

void run_boot_animation(Terminal& term) {
    hide_cursor();
    fill_rect(term, 0, 0, 25, 80, 0x00);
    bool skip = false;

    unsigned char fade[4] = {0x08, 0x07, 0x0f, 0x0b};
    for (int i = 0; i < 4; i++) {
        draw_logo(term, fade[i]);
        if (!skip) {
            skip = boot_wait(25);
        }
    }

    for (int i = 0; i < 21; i++) {
        put_at(term, 11, 29 + i, 0xCD, 0x0b);
    }

    const char* tagline = "Built from scratch in C++ and assembly";
    print_at(term, 13, (80 - text_length(tagline)) / 2, tagline, 0x08);

    print_at(term, 16, 19, "[", 0x07);
    print_at(term, 16, 60, "]", 0x07);
    for (int i = 0; i < 40; i++) {
        put_at(term, 16, 20 + i, 0xB0, 0x08);
    }

    for (int i = 0; i < 40; i++) {
        if (i == 0) {
            draw_status(term, "Checking for a data disk...");
            disk_init();
        } else if (i == 14) {
            draw_status(term, "Loading your files...");
            disk_load();
            settings_load();
        } else if (i == 30) {
            draw_status(term, "Starting the desktop...");
        }
        put_at(term, 16, 20 + i, 0xDB, 0x0a);
        if (!skip) {
            skip = boot_wait(4);
        }
    }

    if (!skip) {
        draw_status(term, "Welcome to XIE!");
        beep(523, 10);
        skip = boot_wait(12);
        if (!skip) {
            beep(659, 10);
            skip = boot_wait(12);
        }
        if (!skip) {
            beep(784, 25);
            boot_wait(40);
        }
    }

    asm volatile ("cli");
    key_tail = key_head;
    asm volatile ("sti");
}

extern "C" void kmain() {
    inb(0x3DA);
    outb(0x3C0, 0x30);
    outb(0x3C0, inb(0x3C1) & 0xF7);
    gfx_init();
    text_setup();
    Terminal term;
    term.init();
    g_term = &term;
    shift_held = false;
    extended = false;
    init_heap();
    init_files();
    init_tasks();
    init_security();
    init_interrupts();
    seed_canary();
    g_security.sandbox = 1; g_security.encryption = 1; g_security.login_gate = 1; g_security.note[0] = 0;
    { const char* nt = "Argon2id log-on, canary, read-only kernel"; int q = 0; while (nt[q] && q < 47) { g_security.note[q] = nt[q]; q++; } g_security.note[q] = 0; }
    paging_on();                      // from here on page 0 is unmapped and the kernel code is read-only
    lock_tables();                    // the interrupt table and the segment table become read-only
    enable_smap();                    // ... and may not touch app memory by accident either
    enable_smep();                    // the kernel itself may never run code that sits in a user page
    ahci_init();
    nvme_init();
    if (usb_init() && usb_mouse_present()) mouse_present = true;      // USB keyboard, mouse and flash drive (before the disk is looked for)
    if (gfx_ok) {
        gfx_cursor_show(true);
        gdlg_boot_splash();
        gdlg_logon();
        g_security.network = net_up() ? 2 : (net_present() ? 1 : 0);
        gfx_shell_main(term);
    } else {
        run_boot_animation(term);
        run_desktop(term);
    }
}
