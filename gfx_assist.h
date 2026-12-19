// XIE Assistant: public interface of the "brain" (the part that understands text) and its link to the OS.
// The brain is pure logic: it never touches the screen or the disk directly. Everything it does to the machine goes through
// the AssistOS table below (filled in by gapp_assist.cpp for the real OS, and by tests/assist_test.cpp for the host tests).
#ifndef GFX_ASSIST_H
#define GFX_ASSIST_H

// ---- 1. security flags -------------------------------------------------------------------------------------------------
// The "security status" skill only REPORTS these numbers. Other modules (sandbox, disk encryption, network stack) set them when
// they start up. The defaults are deliberately honest: nothing is claimed that does not exist yet.
struct AssistSecurity {
    int login_gate;         // 1 = a log-on screen asks before the desktop appears
    int sandbox;            // 0 = programs are NOT isolated, 1 = isolated (user programs cannot touch kernel memory)
    int sandboxed_programs; // how many programs currently run inside the sandbox
    int encryption;         // 0 = data drive not encrypted, 1 = partly (some folders), 2 = whole drive
    int network;            // 0 = no network stack in this build, 1 = present but offline, 2 = online
    int firewall;           // 0 = none, 1 = active
    char note[48];          // optional one-line remark from the owner of the module (shown at the end of the report)
};
extern AssistSecurity g_security;

// ---- 2. the OS bridge --------------------------------------------------------------------------------------------------
// Every field may be 0 (then that skill answers "I can't do that on this build").
typedef bool (*AssistWalkCb)(const char* path, bool is_dir, unsigned size, void* user);   // return false to stop the walk
struct AssistOS {
    unsigned (*ticks)();                                              // hundredths of a second since boot
    void (*open_app)(int app);                                        // GA_* number (gfx_win.h)
    void (*close_app)(int app);
    bool (*minimize_app)(int app);
    bool (*app_open)(int app);
    int  (*window_list)(int* apps, int max);                          // GA_* numbers of the open windows
    void (*datetime)(int* y, int* mo, int* d, int* h24, int* mi, int* s);
    void (*heap)(unsigned* used_kb, unsigned* total_kb);
    void (*disk)(unsigned* free_mb, unsigned* total_mb);              // both 0 when no data drive
    int  (*get_volume)();  void (*set_volume)(int v);                 // 0..15
    int  (*get_mouse)();   void (*set_mouse)(int v);                  // 0 slow, 1 normal, 2 fast
    int  (*get_wallpaper)(); void (*set_wallpaper)(int preset);       // 0..5
    void (*walk)(const char* path, int depth, AssistWalkCb cb, void* user);   // list a folder (depth 0) or everything below it
    bool (*note_append)(const char* text);                            // adds a line to /Documents/notes.txt
    int  (*note_read)(char* buf, int max);                            // last part of the notes file, returns length
    bool (*play_music)(const char* file_name);                        // play a file of /Music in the Media Player
    void (*pause_music)(bool pause);  void (*stop_music)();
    bool (*open_file)(const char* path);                              // opens a picture / text / sound in the right app
    void (*beep)(int hz, int hundredths);
    bool (*save_name)(const char* name);                              // remember the assistant's name in settings
    bool (*save_chat)();                                              // write the conversation to /Documents/assistant-log.txt
    void (*clear_chat)();
};
void assist_set_os(const AssistOS* os);

// ---- 3. the brain abstraction ------------------------------------------------------------------------------------------
// A brain turns one line of the user's text into one reply. Replace the default rule engine with a language model later:
//     static int my_model_reply(const char* text, char* out, int max) { ... return length; }
//     static const AssistBrain my_brain = { "tiny-llm", my_model_reply };
//     assist_set_brain(&my_brain);
// A brain may call assist_rules_reply() to reuse the skills (open apps, timers ...) or assist_skill_call() to run one by name.
struct AssistBrain {
    const char* name;
    int (*reply)(const char* text, char* out, int max);   // returns the reply length; 0 or less = "no answer" (the rules answer instead)
};
extern const AssistBrain assist_brain_rules;
void assist_set_brain(const AssistBrain* b);
const AssistBrain* assist_get_brain();
int  assist_reply(const char* text, char* out, int max);                 // THE entry point used by the chat window
int  assist_rules_reply(const char* text, char* out, int max);           // the built-in rule / intent engine
int  assist_skill_call(const char* skill, const char* args, char* out, int max);   // run one skill by name ("open_app", "calc" ...)
int  assist_skill_count();
const char* assist_skill_name(int i);

// ---- 4. personality, reminders ----------------------------------------------------------------------------------------
void assist_set_name(const char* name);   // default "ARC"
const char* assist_name();
void assist_background_tick();            // call about once a second from anywhere (even when the window is closed): fires timers
int  assist_take_notice(char* out, int max);   // pops one message from a fired timer/reminder (returns its length, 0 = none)
void assist_greeting(char* out, int max); // the first line of a new conversation
void assist_start_chat();                 // forget the conversation context (not the timers)

// ---- 5. pure helpers that are tested on the host ------------------------------------------------------------------------
bool assist_calc(const char* expr, double* result, const char** error);  // arithmetic expression -> number (no libm)
int  assist_format_number(double v, char* out, int max);                 // "3.14159", "1000", "1.5e+20"
#endif
