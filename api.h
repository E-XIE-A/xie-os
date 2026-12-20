#ifndef API_H
#define API_H

// How a program talks to the operating system. A program runs in RING 3 (user mode): it can NOT call kernel
// functions or touch kernel memory. The only door is the "int 0x80" instruction (a system call):
//   eax = which service, ebx = its argument; the answer comes back in eax.
// The functions below are tiny wrappers around that door, so programs can still write  api->print("hi");
struct API {
    static int sys(int number, int argument) {
        int result;
        asm volatile ("int $0x80" : "=a"(result) : "a"(number), "b"(argument) : "memory");
        return result;
    }
    static void exit(int code)                  { sys(0, code); }
    static void print(const char* text)         { sys(1, (__INTPTR_TYPE__)text); }
    static void put_char(char c)                { sys(2, c); }
    static char read_key()                      { return (char)sys(3, 0); }
    static void print_number(unsigned int n)    { sys(4, (int)n); }
    static unsigned int get_ticks()             { return (unsigned int)sys(5, 0); }
    static void set_color(unsigned char color)  { sys(6, color); }
};

#endif
