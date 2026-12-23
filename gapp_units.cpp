// XIE Unit Converter: length, weight and temperature. Whole-number math only (no floating point), results with 2 decimals.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"

// ---- window size and layout (pixels, measured from the top-left corner of the window's inside) ----
#define UW 436
#define UH 364
#define TAB_Y 12
#define TAB_W 132
#define TAB_H 28
#define TAB_STEP 140
#define BOX_X 68
#define BOX_Y 52
#define BOX_W 208
#define BOX_H 28
#define SWAP_X 288
#define CLEAR_X 360
#define BTN_W 64
#define FROM_X 12
#define TO_X 224
#define LIST_Y 114
#define ROW_STEP 24
#define ROW_H 22
#define ROW_W 200
#define RES_Y 312
#define RES_H 40

// ---- colours (Dark Pro turns light greys dark and dark text silver by itself) ----
#define COL_BACK 0xF6F9FD
#define COL_TEXT 0x14202E
#define COL_SOFT 0x405060
#define COL_EDGE 0x8CA2BD
#define COL_BTN  0xDCE6F2

// ---- what the window remembers: places in GWin::s[] ----
#define S_CAT  0     // 0 length, 1 weight, 2 temperature
#define S_FROM 1     // which unit we convert from (row number)
#define S_TO   2     // which unit we convert to (row number)
#define S_INT  3     // digits typed before the point, as a number
#define S_FRAC 4     // digits typed after the point, as a number
#define S_DEC  5     // -1 = no point typed yet, otherwise how many digits follow the point (0, 1 or 2)
#define S_NEG  6     // 1 = minus sign (temperature only)

#define CAT_LENGTH 0
#define CAT_WEIGHT 1
#define CAT_TEMP   2
#define MAX_INT 999999                         // biggest whole part that can be typed

typedef unsigned long long u64;                // a whole number with 64 bits (0 to about 18 million million million)

// ---- the units ----
// size = how many tiny base steps fit in one unit. The steps are chosen so that every size is an exact whole number:
//   length: 1 step = 0.1 millimeter        weight: 1 step = 1/1600 milligram
struct Unit { const char* name; unsigned int size; };
static const Unit length_units[8] = {
    { "Millimeters", 10 }, { "Centimeters", 100 }, { "Meters", 10000 }, { "Kilometers", 10000000 },
    { "Inches", 254 }, { "Feet", 3048 }, { "Yards", 9144 }, { "Miles", 16093440 }
};
static const Unit weight_units[5] = {
    { "Milligrams", 1600 }, { "Grams", 1600000 }, { "Kilograms", 1600000000 },
    { "Ounces", 45359237 }, { "Pounds", 725747792 }
};
static const Unit temp_units[3] = { { "Celsius", 0 }, { "Fahrenheit", 0 }, { "Kelvin", 0 } };   // temperature uses formulas, not sizes
static const char* const cat_name[3] = { "Length", "Weight", "Temperature" };

static const Unit* cat_units(int cat) {
    if (cat == CAT_LENGTH) return length_units;
    if (cat == CAT_WEIGHT) return weight_units;
    return temp_units;
}
static int cat_count(int cat) {
    if (cat == CAT_LENGTH) return 8;
    if (cat == CAT_WEIGHT) return 5;
    return 3;
}

// ---- whole-number math ----
// 64-bit division done by hand (long division in binary), because the 32-bit build has no 64-bit "/" or "%".
// Gives top / bottom and puts what is left over in *rest. bottom must not be 0.
static u64 divide(u64 top, unsigned int bottom, unsigned int* rest) {
    u64 answer = 0, left = 0;
    for (int i = 0; i < 64; i++) {
        left = (left << 1) | (top >> 63);      // bring down the next binary digit of top
        top = top << 1;
        answer = answer << 1;
        if (left >= bottom) { left = left - bottom; answer = answer | 1; }
    }
    *rest = (unsigned int)left;
    return answer;
}
// The same, rounded to the nearest whole number (exactly half goes up).
static u64 divide_round(u64 top, unsigned int bottom) {
    unsigned int rest;
    u64 answer = divide(top, bottom, &rest);
    if (rest >= bottom - rest) answer = answer + 1;
    return answer;
}
// 32-bit division rounded to nearest, also right for negative numbers.
static int div_round(int a, int b) {
    if (a < 0) return -((-a + b / 2) / b);
    return (a + b / 2) / b;
}

// The number in the box, in hundredths: 12.5 becomes 1250.
static int typed_hundredths(const GWin* w) {
    int frac = w->s[S_FRAC];
    if (w->s[S_DEC] == 1) frac = frac * 10;    // ".5" means 50 hundredths
    int v = w->s[S_INT] * 100 + frac;
    return w->s[S_NEG] ? -v : v;
}

// Does the conversion. *neg and *out receive the sign and the answer in hundredths. false = colder than absolute zero.
static bool convert(const GWin* w, bool* neg, u64* out) {
    int cat = w->s[S_CAT], from = w->s[S_FROM], to = w->s[S_TO];
    int v = typed_hundredths(w);
    if (cat != CAT_TEMP) {
        const Unit* u = cat_units(cat);
        *neg = false;
        *out = divide_round((u64)(unsigned int)v * u[from].size, u[to].size);
        return true;
    }
    // Temperature: first into ninths of a hundredth of a kelvin (so the 5/9 of Fahrenheit stays exact), then out again.
    int k9;
    if (from == 0) k9 = (v + 27315) * 9;
    else if (from == 1) k9 = (v - 3200) * 5 + 27315 * 9;
    else k9 = v * 9;
    if (k9 < 0) return false;
    int r;
    if (to == 0) r = div_round(k9 - 27315 * 9, 9);
    else if (to == 1) r = div_round(k9 - 27315 * 9 + 3200 * 5, 5);
    else r = div_round(k9, 9);
    *neg = r < 0;
    *out = (u64)(unsigned int)(r < 0 ? -r : r);
    return true;
}

// ---- text helpers: each one adds to the text in o at position n and returns the new end ----
static int put_text(char* o, int n, const char* s) {
    while (*s) o[n++] = *s++;
    o[n] = 0;
    return n;
}
static int put_number(char* o, int n, u64 v) {
    char t[24];
    int k = 0;
    do {                                       // the digits come out last one first
        unsigned int digit;
        v = divide(v, 10, &digit);
        t[k++] = (char)('0' + digit);
    } while (v != 0);
    while (k > 0) o[n++] = t[--k];             // turn them around
    o[n] = 0;
    return n;
}
static int put_hundredths(char* o, int n, bool neg, u64 v) {
    unsigned int cents;
    u64 whole = divide(v, 100, &cents);
    if (neg) o[n++] = '-';
    n = put_number(o, n, whole);
    o[n++] = '.';
    o[n++] = (char)('0' + cents / 10);
    o[n++] = (char)('0' + cents % 10);
    o[n] = 0;
    return n;
}
static int put_typed(const GWin* w, char* o, int n) {      // the number exactly as it was typed
    if (w->s[S_NEG]) o[n++] = '-';
    n = put_number(o, n, (u64)(unsigned int)w->s[S_INT]);
    if (w->s[S_DEC] >= 0) o[n++] = '.';
    if (w->s[S_DEC] == 2) o[n++] = (char)('0' + w->s[S_FRAC] / 10);
    if (w->s[S_DEC] >= 1) o[n++] = (char)('0' + w->s[S_FRAC] % 10);
    o[n] = 0;
    return n;
}

// ---- actions ----
static void clear_number(GWin* w) { w->s[S_INT] = 0; w->s[S_FRAC] = 0; w->s[S_DEC] = -1; w->s[S_NEG] = 0; }
static void set_category(GWin* w, int cat) {
    static const int first_from[3] = { 7, 4, 1 };          // miles, pounds, Fahrenheit
    static const int first_to[3] = { 3, 2, 0 };            // kilometers, kilograms, Celsius
    w->s[S_CAT] = cat;
    w->s[S_FROM] = first_from[cat];
    w->s[S_TO] = first_to[cat];
    if (cat != CAT_TEMP) w->s[S_NEG] = 0;                  // lengths and weights are never negative
}
static void swap_units(GWin* w) { int t = w->s[S_FROM]; w->s[S_FROM] = w->s[S_TO]; w->s[S_TO] = t; }
static void type_digit(GWin* w, int d) {
    if (w->s[S_DEC] < 0) {
        int v = w->s[S_INT] * 10 + d;
        if (v <= MAX_INT) w->s[S_INT] = v;
    } else if (w->s[S_DEC] < 2) {
        w->s[S_FRAC] = w->s[S_FRAC] * 10 + d;
        w->s[S_DEC]++;
    }
}
static void backspace(GWin* w) {
    if (w->s[S_DEC] > 0) { w->s[S_FRAC] = w->s[S_FRAC] / 10; w->s[S_DEC]--; }
    else if (w->s[S_DEC] == 0) w->s[S_DEC] = -1;           // take the point away
    else if (w->s[S_INT] > 0) w->s[S_INT] = w->s[S_INT] / 10;
    else w->s[S_NEG] = 0;
}

// ---- drawing ----
static void draw_button(int x, int y, int bw, int bh, const char* label, bool chosen) {
    gfx_fill(x, y, bw, bh, chosen ? COL_TEXT : COL_BTN);
    gfx_rect(x, y, bw, bh, COL_EDGE);
    gfx_text(x + (bw - gfx_text_width(label)) / 2, y + (bh - 16) / 2, label, chosen ? C_WHITE : COL_TEXT, -1);
}
static void un_draw(GWin* w, int cx, int cy) {
    int cat = w->s[S_CAT];
    const Unit* u = cat_units(cat);
    gfx_fill(cx, cy, w->cw, w->ch, COL_BACK);
    for (int i = 0; i < 3; i++) draw_button(cx + FROM_X + i * TAB_STEP, cy + TAB_Y, TAB_W, TAB_H, cat_name[i], i == cat);
    // the number box
    gfx_text(cx + FROM_X, cy + BOX_Y + 6, "Value", COL_SOFT, -1);
    gfx_fill(cx + BOX_X, cy + BOX_Y, BOX_W, BOX_H, C_WHITE);
    gfx_rect(cx + BOX_X, cy + BOX_Y, BOX_W, BOX_H, COL_EDGE);
    char num[32];
    int n = put_typed(w, num, 0);
    gfx_text_bold(cx + BOX_X + 8, cy + BOX_Y + 6, num, COL_TEXT, -1);
    gfx_fill(cx + BOX_X + 10 + n * 8, cy + BOX_Y + 6, 2, 16, COL_TEXT);                // the typing mark
    draw_button(cx + SWAP_X, cy + BOX_Y, BTN_W, BOX_H, "Swap", false);
    draw_button(cx + CLEAR_X, cy + BOX_Y, BTN_W, BOX_H, "Clear", false);
    // the two unit lists
    gfx_text(cx + FROM_X, cy + LIST_Y - 20, "From", COL_SOFT, -1);
    gfx_text(cx + TO_X, cy + LIST_Y - 20, "To", COL_SOFT, -1);
    for (int i = 0; i < cat_count(cat); i++) {
        int y = cy + LIST_Y + i * ROW_STEP;
        draw_button(cx + FROM_X, y, ROW_W, ROW_H, u[i].name, i == w->s[S_FROM]);
        draw_button(cx + TO_X, y, ROW_W, ROW_H, u[i].name, i == w->s[S_TO]);
    }
    // the answer
    char line[96];
    bool neg = false;
    u64 answer = 0;
    if (convert(w, &neg, &answer)) {
        n = put_typed(w, line, 0);
        n = put_text(line, n, " ");
        n = put_text(line, n, u[w->s[S_FROM]].name);
        gfx_text(cx + FROM_X, cy + RES_Y, line, COL_SOFT, -1);
        n = put_text(line, 0, "= ");
        n = put_hundredths(line, n, neg, answer);
        n = put_text(line, n, " ");
        n = put_text(line, n, u[w->s[S_TO]].name);
        if (answer == 0 && cat != CAT_TEMP && typed_hundredths(w) != 0) put_text(line, n, " (less than 0.01)");
        gfx_text_bold(cx + FROM_X, cy + RES_Y + RES_H - 18, line, COL_TEXT, -1);
    } else {
        gfx_text_bold(cx + FROM_X, cy + RES_Y + RES_H - 18, "That is colder than absolute zero", 0xB04030, -1);
    }
}

// ---- mouse and keyboard ----
static bool inside(int x, int y, int bx, int by, int bw, int bh) { return x >= bx && x < bx + bw && y >= by && y < by + bh; }
static bool un_click(GWin* w, int x, int y) {
    for (int i = 0; i < 3; i++)
        if (inside(x, y, FROM_X + i * TAB_STEP, TAB_Y, TAB_W, TAB_H)) { set_category(w, i); return true; }
    if (inside(x, y, SWAP_X, BOX_Y, BTN_W, BOX_H)) { swap_units(w); return true; }
    if (inside(x, y, CLEAR_X, BOX_Y, BTN_W, BOX_H)) { clear_number(w); return true; }
    for (int i = 0; i < cat_count(w->s[S_CAT]); i++) {
        int by = LIST_Y + i * ROW_STEP;
        if (inside(x, y, FROM_X, by, ROW_W, ROW_H)) { w->s[S_FROM] = i; return true; }
        if (inside(x, y, TO_X, by, ROW_W, ROW_H)) { w->s[S_TO] = i; return true; }
    }
    return false;
}
static bool un_key(GWin* w, int key) {
    int count = cat_count(w->s[S_CAT]);
    if (key >= '0' && key <= '9') { type_digit(w, key - '0'); return true; }
    if (key == '.') { if (w->s[S_DEC] < 0) w->s[S_DEC] = 0; return true; }
    if (key == '-') { if (w->s[S_CAT] == CAT_TEMP) w->s[S_NEG] = !w->s[S_NEG]; return true; }
    if (key == '\b') { backspace(w); return true; }
    if (key == 'c' || key == 'C' || key == 27) { clear_number(w); return true; }                 // 27 = Esc
    if (key == 's' || key == 'S') { swap_units(w); return true; }
    if (key == 1) { w->s[S_TO] = (w->s[S_TO] + count - 1) % count; return true; }                // up arrow
    if (key == 2) { w->s[S_TO] = (w->s[S_TO] + 1) % count; return true; }                        // down arrow
    if (key == 3) { set_category(w, (w->s[S_CAT] + 2) % 3); return true; }                       // left arrow
    if (key == 4) { set_category(w, (w->s[S_CAT] + 1) % 3); return true; }                       // right arrow
    return false;
}
static void un_init(GWin* w) { clear_number(w); w->s[S_INT] = 1; set_category(w, CAT_LENGTH); }

const GApp gapp_units = { "Unit Converter", icon16_calc, UW, UH, un_init, un_draw, un_click, 0, 0, un_key, 0, 0, 0 };
