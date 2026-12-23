// XIE Network window: what is XIE talking to right now, plus a big switch that cuts the network.
// It only READS the connection log kept by the network code (gfx_net.cpp, section 6b); the only thing it can change is the kill switch.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"
#include "gfx_net.h"

// ---- window size and layout (pixels, measured from the top-left corner of the window's inside) ----
#define NW 624
#define NH 420
#define SW_X 424            // the switch button
#define SW_Y 8
#define SW_W 190
#define SW_H 28
#define ROW_Y 70            // first table row
#define ROW_STEP 20
#define ROWS 16

// ---- colours (Dark Pro turns the light greys dark and dark text silver by itself) ----
#define COL_BACK 0xF6F9FD
#define COL_TEXT 0x14202E
#define COL_SOFT 0x405060
#define COL_EDGE 0x8CA2BD
#define COL_BAD  0xB02A2A
#define COL_OK   0x2A7A3A

static void put_num(char* d, int cap, unsigned v) {
    char t[12]; int n = 0; if (!v) t[n++] = '0'; while (v && n < 11) { t[n++] = (char)('0' + v % 10); v /= 10; }
    int l = 0; while (d[l]) l++;
    while (n && l < cap - 1) d[l++] = t[--n];
    d[l] = 0;
}
static void put_str(char* d, int cap, const char* s) { int l = 0; while (d[l]) l++; while (*s && l < cap - 1) d[l++] = *s++; d[l] = 0; }
static void fit(char* d, int max) { int l = 0; while (d[l]) l++; if (l > max) { d[max - 1] = '~'; d[max] = 0; } }   // shorten with a ~ so columns stay tidy
// "12s", "3m", "2h" for how long ago
static void ago_text(char* d, unsigned s) {
    d[0] = 0;
    if (s < 100) { put_num(d, 12, s); put_str(d, 12, "s ago"); }
    else if (s < 6000) { put_num(d, 12, s / 60); put_str(d, 12, "m ago"); }
    else { put_num(d, 12, s / 3600); put_str(d, 12, "h ago"); }
}
// "1.2 KB" style size
static void size_text(char* d, unsigned b) {
    d[0] = 0;
    if (b < 1024) { put_num(d, 16, b); put_str(d, 16, " B"); }
    else if (b < 1048576) { put_num(d, 16, b / 1024); put_str(d, 16, " KB"); }
    else { put_num(d, 16, b / 1048576); put_str(d, 16, " MB"); }
}

static void nm_draw(GWin* w, int cx, int cy) {
    (void)w;
    gfx_fill(cx, cy, NW, NH, COL_BACK);
    gfx_gradient_v(cx, cy, NW, 44, 0xF4F8FD, 0xDCE6F2); gfx_hline(cx, cy + 43, NW, 0xA9BBD2);
    // status line
    char st[96]; st[0] = 0;
    if (!net_present()) put_str(st, 96, "No network adapter found");
    else if (!net_up()) put_str(st, 96, "Adapter found, no address yet");
    else {
        char ip[16]; net_ip_text(net_ip(), ip);
        put_str(st, 96, "Connected   address "); put_str(st, 96, ip);
        net_ip_text(net_gateway(), ip); put_str(st, 96, "   router "); put_str(st, 96, ip);
    }
    gfx_text_bold(cx + 12, cy + 6, "Network", 0x1F3A5F, -1);
    gfx_text(cx + 12, cy + 24, st, COL_SOFT, -1);
    // the switch
    bool off = net_killed();
    gfx_fill(cx + SW_X, cy + SW_Y, SW_W, SW_H, off ? 0xF4D6D6 : 0xDCE6F2); gfx_rect(cx + SW_X, cy + SW_Y, SW_W, SW_H, off ? COL_BAD : COL_EDGE);
    const char* sl = off ? "Network OFF - turn on" : "Network ON - cut it";
    gfx_text(cx + SW_X + SW_W / 2 - gfx_text_width(sl) / 2, cy + SW_Y + 7, sl, off ? COL_BAD : COL_TEXT, -1);
    // table header
    gfx_text(cx + 10, cy + 50, "When", COL_SOFT, -1); gfx_text(cx + 80, cy + 50, "Who", COL_SOFT, -1); gfx_text(cx + 154, cy + 50, "What", COL_SOFT, -1);
    gfx_text(cx + 204, cy + 50, "Where to", COL_SOFT, -1); gfx_text(cx + 456, cy + 50, "In / out", COL_SOFT, -1); gfx_text(cx + 560, cy + 50, "Result", COL_SOFT, -1);
    gfx_hline(cx, cy + 66, NW, 0xBCC9DA);
    int shown = 0;
    for (int i = 0; i < ROWS; i++) {
        NetLogView v;
        if (!net_log_get(i, &v)) break;
        int y = cy + ROW_Y + i * ROW_STEP;
        if (v.state == 2) gfx_fill(cx + 4, y - 2, NW - 8, ROW_STEP - 2, 0xFBE9E9);
        char t[16]; ago_text(t, v.ago);
        gfx_text(cx + 10, y, t, COL_SOFT, -1);
        char who[10]; who[0] = 0; put_str(who, 10, v.who); fit(who, 9);
        gfx_text(cx + 80, y, who, COL_TEXT, -1);
        gfx_text(cx + 154, y, v.what == 1 ? "DNS" : v.what == 2 ? "TCP" : v.what == 3 ? "PING" : "NOTE", COL_TEXT, -1);
        char dest[44]; dest[0] = 0; put_str(dest, 44, v.dest); fit(dest, 30);
        gfx_text(cx + 204, y, dest, COL_TEXT, -1);
        if (v.what == 2 && v.port) {
            char a[16], b[16], io[40]; size_text(a, v.in_b); size_text(b, v.out_b); io[0] = 0;
            put_str(io, 40, a); put_str(io, 40, " / "); put_str(io, 40, b); fit(io, 14);
            gfx_text(cx + 456, y, io, COL_SOFT, -1);
        }
        const char* rs = v.state == 0 ? "open" : v.state == 1 ? "done" : v.state == 2 ? "REFUSED" : "failed";
        gfx_text(cx + 560, y, rs, v.state == 2 ? COL_BAD : (v.state == 3 ? COL_SOFT : (v.state == 0 ? COL_OK : COL_TEXT)), -1);
        shown++;
    }
    if (!shown) gfx_text(cx + 10, cy + ROW_Y, "Nothing yet: XIE has not talked to anyone since it started.", COL_SOFT, -1);
    gfx_hline(cx, cy + NH - 28, NW, 0xBCC9DA);
    gfx_text(cx + 10, cy + NH - 20, "Newest first. Nobody can connect in. REFUSED = blocked by XIE rules.", COL_SOFT, -1);
}
static bool nm_click(GWin* w, int x, int y) {
    (void)w;
    if (x >= SW_X && x < SW_X + SW_W && y >= SW_Y && y < SW_Y + SW_H) { net_kill(!net_killed()); return true; }
    return false;
}
static bool nm_key(GWin* w, int key) {
    (void)w;
    if (key == ' ' || key == '\n') { net_kill(!net_killed()); return true; }      // keyboard: Space or Enter flips the switch
    return false;
}
static bool nm_tick(GWin* w) { (void)w; return true; }           // once a second: the table is live

const GApp gapp_netmon = { "Network", icon16_sysinfo, NW, NH, 0, nm_draw, nm_click, 0, 0, nm_key, nm_tick, 0 };
