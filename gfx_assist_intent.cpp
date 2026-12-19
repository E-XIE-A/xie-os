// XIE Assistant brain, part 4: the intent engine. Weighted keyword scoring (typo tolerant), phrases, context memory,
// the brain abstraction and the public API. No OS code in here.
#include "gfx_assist_int.h"

// keyword lists: '!' = strong word (3 points), '+' = medium (2), plain = weak (1). A word counts once; typos count 70%.
struct IntentDef { unsigned char id; const char* name; const char* kw; const char* hint; };
static const IntentDef intents[] = {
    { I_OPEN, "open_app", "!open +start +run show bring load", "open <app>" }, { I_CLOSE, "close_app", "!close", "close <app>" }, { I_MIN, "minimize_app", "!minimize +min", "minimise <app>" },
    { I_STATUS, "status", "!status +report +diagnostics +health +overview +system check", "system status" }, { I_UPTIME, "uptime", "!uptime +long +running +since +boot", "uptime" },
    { I_MEMORY, "memory", "!memory +usage +used", "memory usage" }, { I_DISK, "disk", "!disk +space +free drive", "free disk space" },
    { I_TIME, "time", "!time +clock +hour", "what time is it" }, { I_DATE, "date", "!date +today +day +month +year", "what is the date" },
    { I_WINDOWS, "windows", "+windows +apps +programs +applications +tasks +running +active", "what is open" },
    { I_VOLUME, "volume", "!volume +sound +audio +vol +speakers loud quiet up down more less", "volume 50%" }, { I_MOUSE, "mouse", "!mouse !cursor !pointer +trackpad +sensitivity", "mouse faster" },
    { I_WALL, "wallpaper", "!wallpaper !background +backdrop +theme +desktop", "wallpaper sunset" }, { I_LIST, "list_files", "!list +folder +directory +contents +inside in files", "list music" },
    { I_FIND, "find_file", "!find !search +locate +where +lookup file", "find <file>" }, { I_NOTE, "note", "!note +remember +jot +memo +write", "note: buy milk" },
    { I_NOTES, "read_notes", "!notes read show view display", "read my notes" }, { I_CALC, "calc", "!calculate !compute +solve +math", "12*(3+4)" },
    { I_CONVERT, "convert", "!convert +conversion how many", "5 km in miles" }, { I_TIMER, "timer", "!timer +countdown +stopwatch set", "timer 10 minutes" },
    { I_REMIND, "remind", "!remind !reminder", "remind me in 5 minutes to stretch" }, { I_ALARM, "alarm", "!alarm +wake", "alarm at 7:30 am" },
    { I_CANCEL, "cancel_timers", "!cancel +stop +clear +delete +timer +alarm +reminder", "cancel timers" },
    { I_TIMERS, "list_timers", "+reminders +timers +alarms +pending +active list show what any many", "my timers" }, { I_PLAY, "play_music", "!play +listen +music +song +track +tune hear", "play neon tide" },
    { I_MUSICCTL, "music_control", "!pause !resume +stop +music +song +playing +playback", "pause music" },
    { I_SECURITY, "security", "!security !sandbox !sandboxed !encryption !encrypted !firewall !antivirus +secure +protection +protected +virus +malware +threat +safe", "security status" },
    { I_NETWORK, "network", "!network !internet !online !wifi !ethernet +connected +connection", "network status" },
    { I_HELP, "help", "!help !capabilities !abilities !skills +commands +features +instructions +guide +manual", "help" },
    { I_GREET, "greet", "!hi +morning +afternoon +evening +greetings", "hello" }, { I_WHO, "who_are_you", "!who +name +yourself +introduce", "who are you" },
    { I_ABOUTAI, "about_ai", "!neural !chatgpt !llm !sentient !conscious +ai +alive +intelligent +model +brain +smart", "are you an AI" }, { I_ABOUTOS, "about_xie", "!xie +kernel +operating", "tell me about XIE" },
    { I_JOKE, "joke", "!joke !pun +funny +laugh +humor +humour", "tell me a joke" }, { I_FACT, "fact", "!fact !facts !trivia +interesting +random +something", "a fun fact" },
    { I_MOTIVATE, "motivate", "!motivate !motivation !inspire !inspiration !encourage !cheer +pep", "motivate me" }, { I_THANKS, "thanks", "!thanks +appreciate +grateful", "thanks" },
    { I_BYE, "bye", "!bye +later +goodnight", "bye" }, { I_SAVECHAT, "save_chat", "+save +export +log !transcript +chat +conversation +history", "save chat" },
    { I_CLEARCHAT, "clear_chat", "!clear +chat +conversation +reset +forget +wipe +screen", "clear chat" }, { I_RENAME, "rename", "!rename +call +name +yourself +named", "call yourself Nova" },
    { I_POWER, "power", "!shutdown !restart !reboot +poweroff +power", "restart" },
    { I_OFFLINE, "offline", "!weather !forecast !news !stocks !email !gmail !youtube !google +translate +directions +traffic", "(weather etc.: not available)" },
};
#define NINT ((int)(sizeof(intents) / sizeof(intents[0])))

struct Phrase { const char* words; int id; int score; };
static const Phrase phrases[] = {
    { "how are", I_HOWRU, 40 }, { "how you", I_HOWRU, 40 }, { "what up", I_HOWRU, 40 }, { "who are", I_WHO, 40 }, { "what are you", I_WHO, 40 }, { "your name", I_WHO, 40 },
    { "what can", I_HELP, 40 }, { "how use", I_HELP, 35 }, { "what do you do", I_HELP, 40 }, { "your name is", I_RENAME, 60 }, { "call you", I_RENAME, 60 }, { "call yourself", I_RENAME, 60 },
    { "shut down", I_POWER, 40 }, { "power off", I_POWER, 40 }, { "turn off", I_POWER, 20 }, { "good morning", I_GREET, 40 }, { "good evening", I_GREET, 40 }, { "good afternoon", I_GREET, 40 },
    { "good night", I_BYE, 40 }, { "see you", I_BYE, 40 }, { "tell me about xie", I_ABOUTOS, 50 }, { "what is xie", I_ABOUTOS, 50 }, { "are you real", I_ABOUTAI, 40 }, { "are you an", I_ABOUTAI, 30 },
    { "turn it up", I_VOLUME, 40 }, { "turn it down", I_VOLUME, 40 }, { "turn up", I_VOLUME, 30 }, { "turn down", I_VOLUME, 30 }, { "free space", I_DISK, 40 }, { "how much memory", I_MEMORY, 50 },
    { "what time", I_TIME, 40 }, { "what day", I_DATE, 40 }, { "whats open", I_WINDOWS, 50 }, { "whats running", I_WINDOWS, 50 }, { "what is open", I_WINDOWS, 50 }, { "what is running", I_WINDOWS, 50 },
    { "my notes", I_NOTES, 25 }, { "tell me something", I_FACT, 25 }, { "turn on", I_OPEN, 10 },
};
static bool phrase_match(const char* ph) {
    char w[24]; int pos = 0, first = 1;
    for (int start = 0; start < NT; start++) {
        const char* p = ph; int k = 0; bool ok = true;
        while (*p) {
            int n = 0; while (*p && *p != ' ' && n < 22) w[n++] = *p++; w[n] = 0; if (*p == ' ') p++;
            if (start + k >= NT || T[start + k].kind != TK_WORD || !word_like(T[start + k].w, w)) { ok = false; break; }
            k++;
        }
        if (ok) return true;
    }
    (void)pos; (void)first;
    return false;
}
static int score_intent(const IntentDef& d) {
    int total = 0; const char* p = d.kw;
    for (;;) {
        int wt = 1; if (*p == '!') { wt = 3; p++; } else if (*p == '+') { wt = 2; p++; }
        char w[24]; int n = 0; while (*p && *p != ' ' && n < 22) w[n++] = *p++; w[n] = 0;
        int best = 0;
        for (int i = 0; i < NT && best < 10; i++) {
            if (T[i].kind != TK_WORD) continue;
            if (as_eq(T[i].w, w)) best = 10; else if (word_like(T[i].w, w)) best = 9;
        }
        total += wt * best;
        if (*p == ' ') p++; else break;
    }
    return total;
}
int intent_by_name(const char* name) { for (int i = 0; i < NINT; i++) if (as_eq(intents[i].name, name)) return intents[i].id; return -1; }
int assist_skill_count() { return NINT; }
const char* assist_skill_name(int i) { return (i >= 0 && i < NINT) ? intents[i].name : ""; }

// the whole pipeline for one sentence. forced >= 0 skips understanding and runs that skill.
static void pipeline(int forced) {
    int id = I_NONE;
    if (forced >= 0) id = forced;
    else if (answer_pending()) return;
    else {
        bool timey = has_exact("remind") || has_exact("reminder") || has_exact("timer") || has_exact("alarm") || has_exact("volume") || has_exact("set");
        if (!timey && try_math(false)) { C.last_intent = I_CALC; return; }
        bool unit_seen = false; for (int i = 0; i < NT && !unit_seen; i++) unit_seen = unit_find(i, true) >= 0 && T[i].kind == TK_WORD;
        if (!timey && (unit_seen || (C.has_conv && NT <= 4)) && !phrase_match("play") && try_convert()) { C.last_intent = I_CONVERT; return; }
        int sc[NINT], bi = -1, best = 0;
        for (int i = 0; i < NINT; i++) {
            int s = score_intent(intents[i]); int id2 = intents[i].id;
            if (s > 0) {
                if (id2 == C.topic) s += 15;
                if ((id2 == I_OPEN || id2 == I_CLOSE || id2 == I_MIN) && S.napps) s += 20;
                if (id2 == I_LIST && S.folder) s += 20;
                if (id2 == I_FIND && S.file_tok >= 0) s += 20;
                if (id2 == I_VOLUME && S.has_num && S.pct) s += 10;
                if (id2 == I_SECURITY) s += 10;
                if (id2 == I_WALL && S.wall >= 0) s += 10;
                if (id2 == I_TIMER && S.has_dur) s += 10;
                if (id2 == I_REMIND && (S.has_dur || S.has_clock)) s += 10;
                if (id2 == I_ALARM && S.has_clock) s += 10;
                if (id2 == I_WINDOWS && (has_exact("open") || has_exact("what") || has_exact("which"))) s += 30;
            }
            sc[i] = s; if (s > best) { best = s; bi = i; }
        }
        for (unsigned i = 0; i < sizeof(phrases) / sizeof(phrases[0]); i++) if (phrases[i].score > best && phrase_match(phrases[i].words)) { best = phrases[i].score; bi = -2 - (int)i; }
        if (bi <= -2) id = phrases[-2 - bi].id;
        else if (bi >= 0 && best >= 25) id = intents[bi].id;
        // "close ... windows" beats "what windows": a verb in front means an action, not a question
        if (id == I_WINDOWS && (has_exact("close") || has_exact("minimize"))) id = has_exact("close") ? I_CLOSE : I_MIN;
        if (id == I_NONE && S.napps > 0 && best < 25) id = I_OPEN;                       // just an app name: open it
        if (id == I_NONE && S.has_dur && !S.has_num) id = I_TIMER;
        if (id == I_NONE) {                                                              // unknown: offer the two closest skills
            skill_unknown();
            int b1 = -1, b2 = -1;
            for (int i = 0; i < NINT; i++) if (sc[i] >= 10) { if (b1 < 0 || sc[i] > sc[b1]) { b2 = b1; b1 = i; } else if (b2 < 0 || sc[i] > sc[b2]) b2 = i; }
            if (b1 >= 0) { put("\nClosest I have: '"); put(intents[b1].hint); put("'"); if (b2 >= 0) { put(" or '"); put(intents[b2].hint); put("'"); } put("?"); }
            C.last_intent = I_NONE; return;
        }
    }
    run_intent(id);
    C.last_intent = id;
    if (id != I_THANKS && id != I_GREET && id != I_BYE && id != I_HELP) C.topic = (id == I_CLOSE || id == I_MIN) ? I_OPEN : id;
}

int assist_rules_reply(const char* text, char* out, int max) {
    O.p = out; O.max = max; O.n = 0; out[0] = 0;
    while (*text == ' ') text++;
    if (!*text) { put("Say something; I'm all ears. Metaphorically."); return O.n; }
    tokenize(text); find_slots();
    pipeline(-1);
    return O.n;
}
int assist_skill_call(const char* skill, const char* args, char* out, int max) {
    int id = intent_by_name(skill); O.p = out; O.max = max; O.n = 0; out[0] = 0;
    if (id < 0) { put("No such skill."); return O.n; }
    tokenize(args); find_slots(); pipeline(id); return O.n;
}

// ---- brain abstraction ----
const AssistBrain assist_brain_rules = { "rules", assist_rules_reply };
static const AssistBrain* g_brain = &assist_brain_rules;
void assist_set_brain(const AssistBrain* b) { g_brain = b ? b : &assist_brain_rules; }
const AssistBrain* assist_get_brain() { return g_brain; }
int assist_reply(const char* text, char* out, int max) {
    if (max < 2) return 0;
    if (g_brain != &assist_brain_rules) { int n = g_brain->reply(text, out, max); if (n > 0) return n; }
    return assist_rules_reply(text, out, max);
}
void assist_set_os(const AssistOS* os) { OS = os; assist_start_chat(); }
void assist_set_name(const char* name) { if (name && name[0]) as_cpy(g_name, name, 16); }
const char* assist_name() { return g_name; }
void assist_start_chat() { C.topic = I_NONE; C.app = -1; C.pending = P_NONE; C.last_intent = I_NONE; C.has_num = false; C.has_conv = false; }
