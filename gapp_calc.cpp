// XIE Calculator: Windows 2000 look, 32-bit integer arithmetic.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"

// scratch ints in GWin::s[]
#define S_VAL 0      // number shown / being typed
#define S_ACC 1      // left operand
#define S_OP 2       // pending operator char, 0 = none
#define S_NEW 3      // 1 = next digit starts a new number
#define S_ERR 4      // 1 = "Cannot divide by zero"
#define S_PRESS 5    // button drawn pressed (-1 none)
#define S_GRAB 6     // button the mouse went down on (-1 none)

static const char* const labels[17] = {
    "7", "8", "9", "/",
    "4", "5", "6", "*",
    "1", "2", "3", "-",
    "0", "+/-", "C", "+",
    "="
};

#define BX0 10
#define BY0 52
#define BW 48
#define BH 28
#define BPX 52
#define BPY 32

static void btn_rect(int i, int& x, int& y, int& w, int& h) {
    if (i == 16) { x = BX0; y = BY0 + 4 * BPY; w = 204; h = BH; return; }
    x = BX0 + (i % 4) * BPX;
    y = BY0 + (i / 4) * BPY;
    w = BW; h = BH;
}

static int btn_at(int mx, int my) {
    for (int i = 0; i < 17; i++) {
        int x, y, w, h;
        btn_rect(i, x, y, w, h);
        if (mx >= x && my >= y && mx < x + w && my < y + h) return i;
    }
    return -1;
}

static void calc_init(GWin* w) {
    w->s[S_VAL] = 0; w->s[S_ACC] = 0; w->s[S_OP] = 0; w->s[S_NEW] = 1;
    w->s[S_ERR] = 0; w->s[S_PRESS] = -1; w->s[S_GRAB] = -1;
}

static int apply(int a, int b, int op, bool& err) {
    unsigned int ua = (unsigned int)a, ub = (unsigned int)b;
    if (op == '+') return (int)(ua + ub);
    if (op == '-') return (int)(ua - ub);
    if (op == '*') return (int)(ua * ub);
    if (op == '/') {
        if (b == 0) { err = true; return 0; }
        if (b == -1) return (int)(0u - ua);   // avoids the INT_MIN / -1 crash
        return a / b;
    }
    return b;
}

static void do_digit(GWin* w, int d) {
    if (w->s[S_NEW]) { w->s[S_VAL] = d; w->s[S_NEW] = 0; return; }
    int v = w->s[S_VAL];
    if (v > 214748363 || v < -214748363) return;   // keep within 32 bits
    w->s[S_VAL] = (v < 0) ? v * 10 - d : v * 10 + d;
}

static void do_equals(GWin* w) {
    if (w->s[S_OP] == 0) return;
    bool err = false;
    int r = apply(w->s[S_ACC], w->s[S_VAL], w->s[S_OP], err);
    w->s[S_ERR] = err ? 1 : 0;
    w->s[S_VAL] = r;
    w->s[S_OP] = 0;
    w->s[S_NEW] = 1;
}

static void do_op(GWin* w, int op) {
    if (w->s[S_OP] != 0 && w->s[S_NEW]) { w->s[S_OP] = op; return; }   // just change operator
    if (w->s[S_OP] != 0) {
        bool err = false;
        int r = apply(w->s[S_ACC], w->s[S_VAL], w->s[S_OP], err);
        if (err) { w->s[S_ERR] = 1; w->s[S_VAL] = 0; w->s[S_OP] = 0; w->s[S_NEW] = 1; return; }
        w->s[S_VAL] = r;
    }
    w->s[S_ACC] = w->s[S_VAL];
    w->s[S_OP] = op;
    w->s[S_NEW] = 1;
}

static void press(GWin* w, int b) {
    if (w->s[S_ERR] && b != 14) { calc_init(w); }   // any key after an error starts fresh
    if (b == 14) { calc_init(w); return; }          // C
    if (b == 16) { do_equals(w); return; }
    if (b == 13) { w->s[S_VAL] = (int)(0u - (unsigned int)w->s[S_VAL]); return; }   // +/-
    const char c = labels[b][0];
    if (c >= '0' && c <= '9') { do_digit(w, c - '0'); return; }
    do_op(w, c);
}

static int num_to_str(int v, char* out) {
    char tmp[12];
    int n = 0, len = 0;
    unsigned int u = (v < 0) ? (0u - (unsigned int)v) : (unsigned int)v;
    if (u == 0) tmp[n++] = '0';
    while (u > 0) { tmp[n++] = (char)('0' + u % 10); u /= 10; }
    if (v < 0) out[len++] = '-';
    while (n > 0) out[len++] = tmp[--n];
    out[len] = 0;
    return len;
}

static void calc_draw(GWin* w, int cx, int cy) {
    // display
    gfx_fill(cx + 10, cy + 10, 204, 32, C_WHITE);
    gfx_bevel(cx + 10, cy + 10, 204, 32, GFX_SUNKEN);
    char buf[24];
    if (w->s[S_ERR]) {
        const char* m = "Cannot divide by zero";
        int i = 0;
        while (m[i]) { buf[i] = m[i]; i++; }
        buf[i] = 0;
    } else {
        num_to_str(w->s[S_VAL], buf);
    }
    int tw = gfx_text_width(buf);
    gfx_text_bold(cx + 10 + 204 - 6 - tw, cy + 10 + 8, buf, C_TEXT, -1);
    // buttons
    for (int i = 0; i < 17; i++) {
        int x, y, bw, bh;
        btn_rect(i, x, y, bw, bh);
        x += cx; y += cy;
        bool down = (w->s[S_PRESS] == i);
        gfx_fill(x, y, bw, bh, C_FACE);
        gfx_bevel(x, y, bw, bh, down ? GFX_SUNKEN : GFX_RAISED);
        unsigned int col = C_TEXT;
        char c = labels[i][0];
        if (c == '/' || c == '*' || c == '-' || c == '+' || c == '=') col = 0x800000;   // operators dark red
        if (i == 14) col = 0x800000;
        else if (c >= '0' && c <= '9') col = 0x000080;
        int lw = gfx_text_width(labels[i]);
        int o = down ? 1 : 0;
        gfx_text_bold(x + (bw - lw) / 2 + o, y + (bh - 16) / 2 + o, labels[i], col, -1);
    }
}

static bool calc_click(GWin* w, int x, int y) {
    int b = btn_at(x, y);
    w->s[S_GRAB] = b;
    w->s[S_PRESS] = b;
    return true;
}

static bool calc_move(GWin* w, int x, int y, bool left_down) {
    if (w->s[S_GRAB] < 0) return false;
    int np = (left_down && btn_at(x, y) == w->s[S_GRAB]) ? w->s[S_GRAB] : -1;
    if (np == w->s[S_PRESS]) return false;
    w->s[S_PRESS] = np;
    return true;
}

static bool calc_release(GWin* w, int x, int y) {
    int g = w->s[S_GRAB];
    bool fire = (g >= 0 && btn_at(x, y) == g);
    w->s[S_GRAB] = -1;
    w->s[S_PRESS] = -1;
    if (fire) press(w, g);
    return true;
}

static bool calc_key(GWin* w, int key) {
    if (key >= '0' && key <= '9') { if (w->s[S_ERR]) calc_init(w); do_digit(w, key - '0'); return true; }
    if (key == '+') { press(w, 15); return true; }
    if (key == '-') { press(w, 11); return true; }
    if (key == '*') { press(w, 7); return true; }
    if (key == '/') { press(w, 3); return true; }
    if (key == '=' || key == '\n') { press(w, 16); return true; }
    if (key == 'c' || key == 'C' || key == 27) { calc_init(w); return true; }
    if (key == '\b') {
        if (w->s[S_ERR]) { calc_init(w); return true; }
        if (!w->s[S_NEW]) w->s[S_VAL] = w->s[S_VAL] / 10;
        return true;
    }
    return false;
}

const GApp gapp_calc = {
    "Calculator", icon16_calc, 224, 216,
    calc_init, calc_draw, calc_click, calc_move, calc_release, calc_key, 0, 0
};
