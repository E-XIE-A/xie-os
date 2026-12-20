#include "api.h"

extern "C" void program_main(API* api) {
    api->set_color(0x0b);
    api->print("Hello from a program loaded off the disk image!\n");
    api->print("I am not part of the kernel.\n");
    api->set_color(0x0f);
}