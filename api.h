#ifndef API_H
#define API_H

struct API {
    void (*print)(const char* text);
    void (*put_char)(char c);
    char (*read_key)();
    void (*print_number)(unsigned int number);
    unsigned int (*get_ticks)();
    void (*set_color)(unsigned char color);
};

#endif