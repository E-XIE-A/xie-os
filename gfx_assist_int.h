// Internal shared declarations of the assistant brain (not for other modules). See gfx_assist.h for the public interface.
#ifndef GFX_ASSIST_INT_H
#define GFX_ASSIST_INT_H
#include "gfx_assist.h"
#include "gfx_win.h"          // only for the GA_* app numbers

int  as_len(const char* s);
void as_cpy(char* d, const char* s, int n);
bool as_eq(const char* a, const char* b);
char as_lc(char c);

// ---- tokens ----
enum { TK_WORD = 0, TK_NUM = 1, TK_TIME = 2, TK_FILE = 3 };
#define MAXTOK 36
struct Tok { char w[24]; short s, e; unsigned char kind, used; double val; };   // w lower-case; s..e = position in the raw text
extern Tok T[MAXTOK]; extern int NT;
extern char RAW[200];

// ---- slots found in the sentence ----
struct Slots {
    int apps[4]; int napps;           // GA_* numbers named
    bool has_num; double num;         // first plain number
    bool has_dur; long dur;           // duration in seconds ("in 5 minutes")
    bool has_clock; int ch, cm;       // clock time ("at 7:30 pm"), 24 h
    bool pct;                         // the sentence says percent
    int folder;                       // 0 none, 1 documents, 2 music, 3 pictures, 4 videos, 5 system, 6 whole drive
    int wall;                         // wallpaper preset 0..5, -1 none
    int file_tok;                     // index of a token that looks like a file name, -1 none
};
extern Slots S;

// ---- units ----
int  unit_find(int tok, bool after_number);          // index into the unit table or -1
bool unit_convert(double v, int from, int to, double* out);
int  unit_kind(int u);
const char* unit_name(int u);

// ---- matching ----
int  edit_dist(const char* a, const char* b, int limit);           // Damerau-Levenshtein, returns limit+1 if larger
bool word_like(const char* tok, const char* kw);                   // exact or typo-tolerant match
bool tok_is(int i, const char* kw);                                // token i matches keyword (typo tolerant)
bool has_word(const char* kw);                                     // any token matches
bool has_exact(const char* kw);                                    // any token equals (no typo tolerance)
bool is_stop(const char* w);
const char* app_name(int app);
void tokenize(const char* raw);
void find_slots();

// ---- output ----
struct Out { char* p; int max; int n; };
extern Out O;
void put(const char* s);
void putn(double v);
void pick(int n, const char* const* opts);
unsigned rot();
extern const AssistOS* OS;
extern char g_name[16];

// ---- context memory ----
enum { P_NONE, P_APP_OPEN, P_APP_CLOSE, P_APP_MIN, P_TIMER, P_REMIND_MSG, P_NOTE, P_CONV_TO, P_ALARM };
struct Ctx {
    int topic, app, pending, last_intent; double num; bool has_num;
    double cv; int cu, ct; bool has_conv;         // last conversion: value and unit (for "and in feet?")
    long pend_dur; char pend_s[48];           // data waiting for the answer to a clarifying question
    int vol_before_mute;
};
extern Ctx C;

// ---- intents (one per skill) ----
enum { I_NONE, I_OPEN, I_CLOSE, I_MIN, I_STATUS, I_UPTIME, I_MEMORY, I_DISK, I_TIME, I_DATE, I_WINDOWS, I_VOLUME, I_MOUSE, I_WALL, I_LIST, I_FIND,
       I_NOTE, I_NOTES, I_CALC, I_CONVERT, I_TIMER, I_REMIND, I_ALARM, I_CANCEL, I_TIMERS, I_PLAY, I_MUSICCTL, I_SECURITY, I_NETWORK, I_HELP,
       I_GREET, I_HOWRU, I_WHO, I_ABOUTAI, I_ABOUTOS, I_JOKE, I_FACT, I_MOTIVATE, I_THANKS, I_BYE, I_SAVECHAT, I_CLEARCHAT, I_RENAME, I_POWER, I_OFFLINE, I_COUNT };

// ---- skills ----
void run_intent(int id);
int  intent_by_name(const char* name);
void skill_unknown();
bool try_math(bool forced);
bool try_convert();
void timers_tick();
bool answer_pending();
#endif
