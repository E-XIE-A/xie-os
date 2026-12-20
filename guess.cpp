#include "api.h"

int read_number(API* api) {
    int value = 0;
    int digits = 0;
    while (true) {
        char c = api->read_key();
        if (c == '\n') {
            if (digits > 0) {
                api->put_char('\n');
                return value;
            }
        } else if (c == '\b') {
            if (digits > 0) {
                digits--;
                value = value / 10;
                api->put_char('\b');
            }
        } else if (c >= '0' && c <= '9' && digits < 4) {
            value = value * 10 + (c - '0');
            digits++;
            api->put_char(c);
        }
    }
}

extern "C" void program_main(API* api) {
    unsigned int seed = api->get_ticks();
    int secret = (seed * 7 + 13) % 100 + 1;
    int tries = 0;

    api->print("I'm thinking of a number from 1 to 100.\n");
    while (true) {
        api->print("Your guess: ");
        int guess = read_number(api);
        tries++;
        if (guess < secret) {
            api->print("Too low.\n");
        } else if (guess > secret) {
            api->print("Too high.\n");
        } else {
            api->print("Correct! Tries: ");
            api->print_number(tries);
            api->print("\n");
            return;
        }
    }
}