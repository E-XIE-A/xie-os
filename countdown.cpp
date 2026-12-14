#include "api.h"

void wait_seconds(API* api, unsigned int seconds) {
    unsigned int start = api->get_ticks();
    while (api->get_ticks() - start < seconds * 100) {
    }
}

extern "C" void program_main(API* api) {
    api->set_color(0x0e);
    api->print("Countdown starting...\n");
    for (int i = 5; i > 0; i--) {
        api->print_number(i);
        api->print("\n");
        wait_seconds(api, 1);
    }
    api->print("Liftoff!\n");
    api->set_color(0x0f);
}