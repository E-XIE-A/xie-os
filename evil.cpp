#include "api.h"

// A test program that behaves BADLY on purpose. Every attack must be stopped by the CPU or the kernel.
// Run it with:  run evil   then press a digit 1-8.
extern "C" void program_main(API* api) {
    api->set_color(0x0c);
    api->print("EVIL test - pick an attack:\n");
    api->print(" 1 write kernel memory   2 read the screen buffer\n");
    api->print(" 3 cli (stop interrupts) 4 hlt (stop the CPU)\n");
    api->print(" 5 read keyboard port    6 jump into the kernel\n");
    api->print(" 7 bad pointer to print  8 write past my memory\n");
    api->print(" a run code from stack   b run code from data\n");
    api->print(" c change my own code\n");
    char k = api->read_key();
    api->print("Trying it...\n");
    if (k == '1') {
        *(volatile unsigned int*)0x210000 = 0xDEADBEEF;
    } else if (k == '2') {
        volatile unsigned int v = *(volatile unsigned int*)0x2100000;
        (void)v;
    } else if (k == '3') {
        asm volatile ("cli");
    } else if (k == '4') {
        asm volatile ("hlt");
    } else if (k == '5') {
        unsigned char v;
        asm volatile ("inb $0x60, %0" : "=a"(v));
    } else if (k == '6') {
        ((void (*)())0x210000)();
    } else if (k == '7') {
        api->print((const char*)0x210000);
    } else if (k == '8') {
        *(volatile unsigned int*)0x420000 = 1;
    } else if (k == 'a') {
        volatile unsigned char code[4] = { 0xC3, 0x90, 0x90, 0x90 };   // a single "ret" instruction, written as DATA on the stack
        ((void (*)())code)();
    } else if (k == 'b') {
        *(volatile unsigned char*)0x401000 = 0xC3;                     // the same "ret", written into the program's data pages
        ((void (*)())0x401000)();
    } else if (k == 'c') {
        *(volatile unsigned char*)0x400000 = 0x90;                     // overwrite the first instruction of my own code
    }
    api->print("The attack WORKED. (this must never be printed)\n");
}
