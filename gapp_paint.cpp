// XIE Paint: a simple paint program for the pixel window manager (Dark Pro look).
// Client area 420x330.  Everything is integer math, no libraries.
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"

// ---------- layout constants (client-relative pixels) ----------
#define CW 330                 // canvas width in pixels
#define CH 250                 // canvas height in pixels
#define CANVAS_X 59            // canvas top-left inside the client area (after the 1px sunken border)
#define CANVAS_Y 5
#define TOOL_X 4               // toolbox top-left
#define TOOL_Y 4
#define PAL_X 44               // palette top-left
#define PAL_Y 262
#define PAL_COLS 14
#define SW_SIZE 16             // palette swatch size
#define FG_X 4                 // current colour box
#define FG_Y 262
#define CLR_X 290              // Clear button
#define CLR_Y 262
#define CLR_W 64
#define CLR_H 24
#define STACK_MAX 4096

enum { T_PENCIL = 0, T_BRUSH, T_ERASER, T_FILL, T_LINE, T_RECT, T_FRECT, T_PICK, T_COUNT };

// ---------- the 28 colours: 16 classic + 12 extra shades ----------
static const unsigned int pal28[28] = {
    0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xC0C0C0,
    0x808080, 0xFF0000, 0x00FF00, 0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF,
    0xFF8000, 0x804000, 0xFF80C0, 0xFFFF80, 0x80FF80, 0x80C0FF,
    0x004000, 0x004040, 0x000040, 0x8080FF, 0xC0A060, 0x404040
};

// ---------- Dark Pro colours for everything around the canvas (the canvas keeps its real colours) ----------
#define FACE  0x1B1D22             // window background
#define PANEL 0x24272E             // buttons
#define EDGE  0x3C414B             // thin frames
#define HOT   0x8E98A8             // frame of the chosen tool / colour
#define INK   0xC8CCD4             // icon outlines and text

// ---------- state (static globals, one Paint window at a time) ----------
static unsigned char* const canvas = (unsigned char*)0x2880000;   // palette indices 0..27, 15 = white. Lives in high RAM: the kernel BSS must stay below 0xA0000 (VGA window)
static int stack_buf[STACK_MAX];        // explicit stack for flood fill (packed y*CW+x)
static bool inited = false;
static int tool = T_PENCIL;
static int fg = 0;                      // current colour index
static bool drawing = false;            // a drag started on the canvas
static int last_x, last_y;              // previous point of the drag (canvas coords)
static int start_x, start_y;            // where the drag started
static int cur_x, cur_y;                // current drag point (clamped to canvas), for rubber band
static int hover_x = -1, hover_y = -1;  // pointer position over canvas, -1 = not over canvas
static int org_x, org_y;                // screen position of the canvas (set by draw), for previews

static void clear_canvas() {
    for (int i = 0; i < CW * CH; i++) canvas[i] = 15;
}

static void ensure() {
    if (!inited) {
        inited = true;
        clear_canvas();
        tool = T_PENCIL;
        fg = 0;
        drawing = false;
        hover_x = -1;
        hover_y = -1;
    }
}

static int clampi(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static int absi(int v) { return v < 0 ? -v : v; }

// Put a square of side 'size' with top-left offset 'off' (so centred-ish) at canvas point x,y.
// preview == true draws on screen instead of into the canvas.
static void put(int x, int y, int size, int off, int col, bool preview) {
    int x0 = x - off, y0 = y - off;
    for (int j = 0; j < size; j++) {
        for (int i = 0; i < size; i++) {
            int px = x0 + i, py = y0 + j;
            if (px < 0 || py < 0 || px >= CW || py >= CH) continue;
            if (preview) gfx_pixel(org_x + px, org_y + py, pal28[col]);
            else canvas[py * CW + px] = (unsigned char)col;
        }
    }
}

// Bresenham line from (x0,y0) to (x1,y1); every point calls put().
static void line_do(int x0, int y0, int x1, int y1, int size, int off, int col, bool preview) {
    int dx = absi(x1 - x0), dy = -absi(y1 - y0);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    // guard: never loop more than a few thousand steps
    for (int n = 0; n < 4000; n++) {
        put(x0, y0, size, off, col, preview);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

// Rectangle between two corners, outline or filled, into canvas or preview.
static void rect_do(int x0, int y0, int x1, int y1, bool filled, int col, bool preview) {
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    if (preview) {
        unsigned int c = pal28[col];
        if (filled) {
            gfx_fill(org_x + x0, org_y + y0, x1 - x0 + 1, y1 - y0 + 1, c);
        } else {
            gfx_hline(org_x + x0, org_y + y0, x1 - x0 + 1, c);
            gfx_hline(org_x + x0, org_y + y1, x1 - x0 + 1, c);
            gfx_vline(org_x + x0, org_y + y0, y1 - y0 + 1, c);
            gfx_vline(org_x + x1, org_y + y0, y1 - y0 + 1, c);
        }
        return;
    }
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            if (filled || x == x0 || x == x1 || y == y0 || y == y1)
                canvas[y * CW + x] = (unsigned char)col;
        }
    }
}

// Flood fill with an explicit stack of scanline seeds (no recursion).
static void flood_fill(int sx, int sy, int newc) {
    int oldc = canvas[sy * CW + sx];
    if (oldc == newc) return;
    int sp = 0;
    stack_buf[sp++] = sy * CW + sx;
    while (sp > 0) {
        int p = stack_buf[--sp];
        int y = p / CW, x = p % CW;
        if (canvas[y * CW + x] != oldc) continue;
        int l = x, r = x;
        while (l > 0 && canvas[y * CW + l - 1] == oldc) l--;
        while (r < CW - 1 && canvas[y * CW + r + 1] == oldc) r++;
        for (int i = l; i <= r; i++) canvas[y * CW + i] = (unsigned char)newc;
        for (int d = -1; d <= 1; d += 2) {
            int ny = y + d;
            if (ny < 0 || ny >= CH) continue;
            bool inrun = false;
            for (int i = l; i <= r; i++) {
                bool match = canvas[ny * CW + i] == oldc;
                if (match && !inrun) {
                    if (sp < STACK_MAX) stack_buf[sp++] = ny * CW + i;   // drop seed if full (bounded)
                    inrun = true;
                } else if (!match) {
                    inrun = false;
                }
            }
        }
    }
}

// ---------- tool glyphs, drawn at the top-left (bx,by) of a 24x24 button ----------
static void diag(int x0, int y0, int x1, int y1, unsigned int c) {
    int dx = absi(x1 - x0), dy = -absi(y1 - y0);
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (int n = 0; n < 200; n++) {
        gfx_pixel(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

static void glyph(int t, int bx, int by) {
    switch (t) {
    case T_PENCIL:
        diag(bx + 6, by + 17, bx + 16, by + 7, 0xFFFF00);
        diag(bx + 7, by + 18, bx + 17, by + 8, 0xFFFF00);
        diag(bx + 5, by + 17, bx + 15, by + 7, INK);
        diag(bx + 8, by + 19, bx + 18, by + 9, INK);
        gfx_pixel(bx + 5, by + 18, INK); gfx_pixel(bx + 5, by + 19, INK);
        gfx_pixel(bx + 6, by + 19, INK);
        gfx_pixel(bx + 6, by + 18, 0xFF8080);
        gfx_pixel(bx + 17, by + 6, 0xFF0000); gfx_pixel(bx + 16, by + 6, 0xFF0000);
        break;
    case T_BRUSH:
        gfx_fill(bx + 5, by + 15, 4, 4, INK);          // 3x3-ish square tip
        gfx_fill(bx + 6, by + 16, 2, 2, 0x808080);
        diag(bx + 9, by + 14, bx + 18, by + 5, 0x804000);
        diag(bx + 10, by + 15, bx + 19, by + 6, 0x804000);
        break;
    case T_ERASER:
        gfx_fill(bx + 5, by + 9, 14, 8, 0xFFC0C0);
        gfx_rect(bx + 5, by + 9, 14, 8, INK);
        gfx_vline(bx + 11, by + 9, 8, INK);
        gfx_fill(bx + 12, by + 10, 6, 6, 0xFFFFFF);
        break;
    case T_FILL:
        gfx_fill(bx + 7, by + 9, 10, 9, 0xC0C0C0);          // bucket body
        gfx_rect(bx + 7, by + 9, 10, 9, INK);
        gfx_hline(bx + 7, by + 12, 10, 0x0000FF);           // paint inside
        gfx_fill(bx + 8, by + 13, 8, 4, 0x0000FF);
        diag(bx + 8, by + 8, bx + 12, by + 4, INK);    // handle
        diag(bx + 16, by + 8, bx + 12, by + 4, INK);
        gfx_pixel(bx + 19, by + 14, 0x0000FF); gfx_pixel(bx + 19, by + 15, 0x0000FF);
        gfx_pixel(bx + 19, by + 16, 0x0000FF);
        break;
    case T_LINE:
        diag(bx + 5, by + 18, bx + 18, by + 5, INK);
        break;
    case T_RECT:
        gfx_rect(bx + 5, by + 7, 15, 11, INK);
        break;
    case T_FRECT:
        gfx_fill(bx + 5, by + 7, 15, 11, 0x808080);
        gfx_rect(bx + 5, by + 7, 15, 11, INK);
        break;
    case T_PICK:
        diag(bx + 6, by + 18, bx + 15, by + 9, INK);
        diag(bx + 7, by + 18, bx + 16, by + 9, 0x808080);
        gfx_fill(bx + 15, by + 5, 5, 5, INK);
        gfx_fill(bx + 16, by + 6, 3, 3, 0xFF0000);
        gfx_pixel(bx + 5, by + 19, INK);
        break;
    }
}

static void int_text(int v, char* out) {   // writes a non-negative int as decimal; returns via out
    char tmp[12];
    int n = 0;
    if (v < 0) v = 0;
    if (v == 0) tmp[n++] = '0';
    while (v > 0) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
    int k = 0;
    while (n > 0) out[k++] = tmp[--n];
    out[k] = 0;
}

static const char* tool_names[T_COUNT] = {
    "Pencil", "Brush", "Eraser", "Fill", "Line", "Rectangle", "Filled rect", "Pick colour"
};

// ---------- callbacks ----------
static void p_init(GWin* w) {
    (void)w;
    inited = false;
    ensure();
}

static void p_draw(GWin* w, int cx, int cy) {
    (void)w;
    ensure();
    gfx_fill(cx, cy, 420, 330, FACE);

    // toolbox: 2 columns x 4 rows of 24x24 buttons
    for (int t = 0; t < T_COUNT; t++) {
        int bx = cx + TOOL_X + (t % 2) * 24, by = cy + TOOL_Y + (t / 2) * 24;
        bool on = (t == tool);
        gfx_fill(bx, by, 23, 23, on ? 0x343945 : PANEL);       // flat button, a little lighter when chosen
        gfx_rect(bx, by, 23, 23, on ? HOT : EDGE);
        glyph(t, bx, by);
    }

    // canvas: sunken frame + rows drawn as runs of equal colour
    gfx_rect(cx + CANVAS_X - 1, cy + CANVAS_Y - 1, CW + 2, CH + 2, EDGE);
    org_x = cx + CANVAS_X;
    org_y = cy + CANVAS_Y;
    for (int y = 0; y < CH; y++) {
        const unsigned char* row = canvas + y * CW;
        int x = 0;
        while (x < CW) {
            int x2 = x + 1;
            while (x2 < CW && row[x2] == row[x]) x2++;
            gfx_fill(org_x + x, org_y + y, x2 - x, 1, pal28[row[x]]);
            x = x2;
        }
    }

    // rubber band preview while dragging a shape
    if (drawing && (tool == T_LINE || tool == T_RECT || tool == T_FRECT)) {
        gfx_clip(org_x, org_y, CW, CH);
        if (tool == T_LINE) line_do(start_x, start_y, cur_x, cur_y, 1, 0, fg, true);
        else rect_do(start_x, start_y, cur_x, cur_y, tool == T_FRECT, fg, true);
        gfx_noclip();
    }

    // current colour box + palette
    gfx_fill(cx + FG_X, cy + FG_Y, 32, 32, pal28[fg]);
    gfx_rect(cx + FG_X, cy + FG_Y, 32, 32, HOT);
    for (int i = 0; i < 28; i++) {
        int sx = cx + PAL_X + (i % PAL_COLS) * SW_SIZE;
        int sy = cy + PAL_Y + (i / PAL_COLS) * SW_SIZE;
        gfx_fill(sx + 1, sy + 1, SW_SIZE - 2, SW_SIZE - 2, pal28[i]);    // a 1-pixel dark gap between the swatches
        gfx_rect(sx, sy, SW_SIZE, SW_SIZE, FACE);
        if (i == fg) { gfx_rect(sx, sy, SW_SIZE, SW_SIZE, 0xFFFFFF); gfx_rect(sx + 1, sy + 1, SW_SIZE - 2, SW_SIZE - 2, 0x000000); }   // white + black ring: visible on every colour
    }

    // Clear button
    gfx_fill(cx + CLR_X, cy + CLR_Y, CLR_W, CLR_H, PANEL);
    gfx_rect(cx + CLR_X, cy + CLR_Y, CLR_W, CLR_H, EDGE);
    gfx_text(cx + CLR_X + (CLR_W - gfx_text_width("Clear")) / 2, cy + CLR_Y + 4, "Clear", INK, -1);

    // status bar
    gfx_fill(cx + 2, cy + 304, 416, 22, 0x15171B); gfx_rect(cx + 2, cy + 304, 416, 22, EDGE);
    gfx_text(cx + 8, cy + 307, tool_names[tool], INK, -1);
    if (hover_x >= 0) {
        char buf[32];
        char a[12], b[12];
        int_text(hover_x, a);
        int_text(hover_y, b);
        int k = 0;
        for (int i = 0; a[i]; i++) buf[k++] = a[i];
        buf[k++] = ',';
        buf[k++] = ' ';
        for (int i = 0; b[i]; i++) buf[k++] = b[i];
        buf[k] = 0;
        gfx_text(cx + 200, cy + 307, buf, 0x8E98A8, -1);
    }
}

static bool p_click(GWin* w, int x, int y) {
    (void)w;
    ensure();
    // toolbox
    if (x >= TOOL_X && x < TOOL_X + 48 && y >= TOOL_Y && y < TOOL_Y + 96) {
        tool = ((y - TOOL_Y) / 24) * 2 + (x - TOOL_X) / 24;
        return true;
    }
    // palette
    if (x >= PAL_X && x < PAL_X + PAL_COLS * SW_SIZE && y >= PAL_Y && y < PAL_Y + 2 * SW_SIZE) {
        int i = ((y - PAL_Y) / SW_SIZE) * PAL_COLS + (x - PAL_X) / SW_SIZE;
        if (i < 28) { fg = i; return true; }
        return false;
    }
    // clear
    if (x >= CLR_X && x < CLR_X + CLR_W && y >= CLR_Y && y < CLR_Y + CLR_H) {
        clear_canvas();
        return true;
    }
    // canvas
    int px = x - CANVAS_X, py = y - CANVAS_Y;
    if (px >= 0 && py >= 0 && px < CW && py < CH) {
        hover_x = px; hover_y = py;
        last_x = start_x = cur_x = px;
        last_y = start_y = cur_y = py;
        switch (tool) {
        case T_PENCIL: put(px, py, 1, 0, fg, false); drawing = true; break;
        case T_BRUSH:  put(px, py, 3, 1, fg, false); drawing = true; break;
        case T_ERASER: put(px, py, 6, 2, 15, false); drawing = true; break;
        case T_FILL:   flood_fill(px, py, fg); break;
        case T_PICK:   fg = canvas[py * CW + px]; break;
        default:       drawing = true; break;   // line / rectangles: wait for release
        }
        return true;
    }
    return false;
}

static bool p_move(GWin* w, int x, int y, bool left_down) {
    (void)w;
    ensure();
    int px = x - CANVAS_X, py = y - CANVAS_Y;
    bool inside = (px >= 0 && py >= 0 && px < CW && py < CH);
    int nhx = inside ? px : -1, nhy = inside ? py : -1;
    bool changed = (nhx != hover_x || nhy != hover_y);
    hover_x = nhx; hover_y = nhy;
    if (drawing && !left_down) {      // lost the release somewhere: commit/stop
        drawing = false;
        return true;
    }
    if (drawing) {
        int qx = clampi(px, 0, CW - 1), qy = clampi(py, 0, CH - 1);
        if (tool == T_PENCIL || tool == T_BRUSH || tool == T_ERASER) {
            int size = tool == T_PENCIL ? 1 : (tool == T_BRUSH ? 3 : 6);
            int off = tool == T_PENCIL ? 0 : (tool == T_BRUSH ? 1 : 2);
            int col = tool == T_ERASER ? 15 : fg;
            if (qx != last_x || qy != last_y) {
                line_do(last_x, last_y, qx, qy, size, off, col, false);
                last_x = qx; last_y = qy;
                return true;
            }
        } else if (tool == T_LINE || tool == T_RECT || tool == T_FRECT) {
            if (qx != cur_x || qy != cur_y) {
                cur_x = qx; cur_y = qy;
                return true;
            }
        }
    }
    return changed;
}

static bool p_release(GWin* w, int x, int y) {
    (void)w;
    ensure();
    if (!drawing) return false;
    drawing = false;
    int qx = clampi(x - CANVAS_X, 0, CW - 1), qy = clampi(y - CANVAS_Y, 0, CH - 1);
    if (tool == T_LINE) line_do(start_x, start_y, qx, qy, 1, 0, fg, false);
    else if (tool == T_RECT || tool == T_FRECT) rect_do(start_x, start_y, qx, qy, tool == T_FRECT, fg, false);
    return true;
}

static bool p_key(GWin* w, int key) {
    (void)w;
    ensure();
    if (key == 'c' || key == 'C') { clear_canvas(); return true; }
    if (key >= '1' && key <= '8') { tool = key - '1'; drawing = false; return true; }
    return false;
}

const GApp gapp_paint = {
    "Paint", icon16_paint, 420, 330,
    p_init, p_draw, p_click, p_move, p_release, p_key, 0, 0
};
