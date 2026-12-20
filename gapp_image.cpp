// XIE Photo Lab: a layered picture editor (like a small Photoshop / Paint.NET).  See docs/photo-lab.md.
//
// How this file is organised (top to bottom):
//   1. small helpers and the "document" (layers, canvas size)
//   2. undo / redo (every change remembers the pixels it overwrote)
//   3. compositing (mixing the layers into one picture) and the zoomable view
//   4. painting tools (brush, pencil, eraser, fill, shapes, text, selection, move, crop)
//   5. colour picker, layers panel, menus and every piece of drawing for the window
//   6. dialogs (new, open, save, adjust, text prompt) and file loading / saving
//   7. mouse + keyboard handling and the exported GApp object
// Pixels are 32-bit numbers 0xAARRGGBB: AA = alpha (255 solid, 0 see-through), then red, green, blue.
#pragma GCC optimize ("Os")      // small code: Photo Lab is big, so we trade a little speed for size (hot loops are marked O2 below)
#include "gfx.h"
#include "gfx_win.h"
#include "gfx_assets.h"
#include "gfx_fat.h"
#include "gfx_jpeg.h"
#include "gfx_png.h"
#include "gapp_image_fx.h"

void* kmalloc(unsigned int size);       // kernel heap (kernel.cpp)
void kfree(void* p);
extern const unsigned char gfx_font_aa_reg[95 * 64];   // the 8x16 anti-aliased font (4-bit alpha, two pixels per byte)

// ---------------------------------------------------------------- layout (all numbers are client-area pixels)
#define PW 900                 // client size of the window
#define PH 600
#define MENU_H 28              // menu bar
#define OPT_Y 28               // tool options bar
#define OPT_H 30
#define TOOL_W 52              // toolbox on the left
#define VX 52                  // the picture view (dark area)
#define VY 58
#define VW 648
#define VH 520
#define PAN_X 700              // right panel (colour + layers)
#define ST_Y 578               // status bar
#define BGVIEW 0x26272B        // dark neutral colour around the canvas
#define MAXW 1024              // biggest canvas
#define MAXH 768
#define MAXL 8                 // most layers
#define HSV_N 120              // colour square size

enum { T_BRUSH, T_PENCIL, T_ERASER, T_FILL, T_PICK, T_LINE, T_RECT, T_ELLIPSE, T_TEXT, T_SELECT, T_MOVE, T_CROP, T_ZOOM, T_HAND, T_COUNT };
static const char* const tool_name[T_COUNT] = { "Brush", "Pencil", "Eraser", "Fill bucket", "Eyedropper", "Line", "Rectangle", "Ellipse", "Text", "Select", "Move", "Crop", "Zoom", "Hand (pan)" };
static const char* const tool_hint[T_COUNT] = {
    "Drag to paint with a soft brush.  [ and ] change the size", "Drag to draw hard-edged pixels", "Drag to erase to transparent",
    "Click to fill a similar-coloured area", "Click to pick a colour from the picture", "Drag to draw a line", "Drag to draw a rectangle",
    "Drag to draw an ellipse", "Click, then type.  Tab = done, Esc = cancel", "Drag a rectangle.  Del clears it.  Click = deselect",
    "Drag to move the selection (or the whole layer)", "Drag a rectangle, then press Enter to crop", "Click to zoom in or out", "Drag to scroll the picture" };

// ---------------------------------------------------------------- the document
struct Layer { unsigned int* px; char name[16]; int vis, opa, blend, id; };   // opa = opacity 0..100, blend 0 normal 1 multiply 2 screen 3 overlay
static Layer L[MAXL];
static int nl = 0, act = 0, next_id = 1, name_no = 1;
static int cw = 0, ch = 0;                          // canvas size
static unsigned int* comp = 0;                      // all visible layers mixed (alpha kept)
static unsigned int* orig = 0;                      // copy of the active layer taken when a stroke starts (for undo and "accumulate" painting)
static unsigned char* mask = 0;                     // per-pixel paint strength of the current stroke (0 outside a stroke)
static unsigned int aux_cap = 0;                    // how many pixels comp/orig/mask can hold
static unsigned int* view = 0;                      // what is shown: VW*VH opaque pixels
static unsigned int* hsvimg = 0;                    // the colour square picture
static bool inited = false, modified = false;
static char docpath[128], msg[72];
static bool msg_err = false;
static const char* const blend_name[4] = { "Normal", "Multiply", "Screen", "Overlay" };

static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }   // keep v between lo and hi
static int iabs(int v) { return v < 0 ? -v : v; }                                      // absolute value
static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static int slen(const char* s) { int n = 0; while (s[n]) n++; return n; }              // length of a text
static void scpy(char* d, const char* s, int n) { int i = 0; for (; i < n - 1 && s[i]; i++) d[i] = s[i]; d[i] = 0; }   // copy a text (at most n-1 letters)
static char lowc(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }      // lower-case letter
static bool has_ext(const char* n, const char* e) { int a = slen(n), b = slen(e); if (a < b) return false; for (int i = 0; i < b; i++) if (lowc(n[a - b + i]) != e[i]) return false; return true; }   // does the name end with e?
static int num(char* o, int v) { char t[12]; int n = 0, l = 0; unsigned u = v < 0 ? (unsigned)-v : (unsigned)v; if (v < 0) o[l++] = '-'; if (!u) t[n++] = '0'; while (u) { t[n++] = (char)('0' + u % 10); u /= 10; } while (n) o[l++] = t[--n]; o[l] = 0; return l; }   // number -> text
static unsigned int isqrt(unsigned int n) { unsigned int r = 0, b = 1u << 30; while (b > n) b >>= 2; while (b) { if (n >= r + b) { n -= r + b; r = (r >> 1) + b; } else r >>= 1; b >>= 2; } return r; }   // whole-number square root
static void say(const char* m, bool err = false) { scpy(msg, m, 72); msg_err = err; }  // show a message in the status bar
static void copy_px(unsigned int* d, const unsigned int* s, unsigned int n) { for (unsigned int i = 0; i < n; i++) d[i] = s[i]; }   // copy n pixels

// Mixes pixel s (strength ea 0..255) over pixel b using a blend mode. Both are non-premultiplied 0xAARRGGBB. This one function is used by painting, layer mixing and merging.
static unsigned int blend_px(unsigned int b, unsigned int s, int ea, int mode) {
    if (ea <= 0) return b;
    int ba = (int)(b >> 24);
    if (ba == 0) return ((unsigned)ea << 24) | (s & 0xFFFFFF);          // nothing underneath: the source simply shows
    int ar = ea + ba - (ea * ba + 127) / 255;                           // resulting alpha
    unsigned int out = (unsigned)ar << 24;
    for (int k = 0; k < 3; k++) {
        int sh = 16 - 8 * k, cb = (int)((b >> sh) & 255), cs = (int)((s >> sh) & 255), bl = cs;
        if (mode == 1) bl = cs * cb / 255;
        else if (mode == 2) bl = 255 - (255 - cs) * (255 - cb) / 255;
        else if (mode == 3) bl = cb < 128 ? 2 * cs * cb / 255 : 255 - 2 * (255 - cs) * (255 - cb) / 255;
        int c2 = cs + (bl - cs) * ba / 255, c;
        if (ba == 255) c = (cb * (255 - ea) + c2 * ea + 127) / 255;
        else c = (cb * ba * (255 - ea) + c2 * ea * 255) / (ar * 255);
        out |= (unsigned)clampi(c, 0, 255) << sh;
    }
    return out;
}

// ---------------------------------------------------------------- colours
static unsigned int fg = 0x000000, bg = 0xFFFFFF;   // foreground / background colour (0xRRGGBB)
static bool edit_bg = false;                        // which of the two the colour picker is changing
static int hue = 0, sat = 0, val = 0;               // picker state: hue 0..359, saturation 0..255, value 0..255
// Hue/saturation/value -> 0xRRGGBB.
static unsigned int hsv_rgb(int h, int s, int v) {
    h %= 360; if (h < 0) h += 360;
    int i = h / 60, f = (h % 60) * 255 / 60, r, g, b;
    int p = v * (255 - s) / 255, q = v * (255 - s * f / 255) / 255, t = v * (255 - s * (255 - f) / 255) / 255;
    switch (i) { case 0: r = v; g = t; b = p; break; case 1: r = q; g = v; b = p; break; case 2: r = p; g = v; b = t; break;
                 case 3: r = p; g = q; b = v; break; case 4: r = t; g = p; b = v; break; default: r = v; g = p; b = q; }
    return ((unsigned)r << 16) | ((unsigned)g << 8) | (unsigned)b;
}
// 0xRRGGBB -> hue/saturation/value (hue stays as it was for grays).
static void rgb_hsv(unsigned int c) {
    int r = (int)((c >> 16) & 255), g = (int)((c >> 8) & 255), b = (int)(c & 255);
    int mx = imax(r, imax(g, b)), mn = imin(r, imin(g, b)), d = mx - mn;
    val = mx; sat = mx ? d * 255 / mx : 0;
    if (d) { int h = mx == r ? 60 * (g - b) / d : (mx == g ? 120 + 60 * (b - r) / d : 240 + 60 * (r - g) / d); if (h < 0) h += 360; hue = h; }
}
static void set_color(unsigned int c) { c &= 0xFFFFFF; if (edit_bg) bg = c; else fg = c; rgb_hsv(c); }   // set the colour being edited
static void pick_apply() { if (edit_bg) bg = hsv_rgb(hue, sat, val); else fg = hsv_rgb(hue, sat, val); }   // picker state -> colour
static bool hsv_dirty = true;                       // the colour square picture must be redrawn (hue changed)

// ---------------------------------------------------------------- undo / redo
// An undo step is either "rect": the old pixels of one rectangle of one layer, or "docswap": whole old layer buffers (crop / rotate).
// Undo and redo both just SWAP the saved pixels with the live ones, so the same record works in both directions.
#define UMAX 64
#define U_SOFT (8u * 1024 * 1024)   // keep at least 20 steps while below this much memory
#define U_HARD (14u * 1024 * 1024)  // never use more than this
struct Undo { int kind, lid, x, y, w, h, dw, dh, dn; unsigned int* buf; };
static Undo us[UMAX], rs[UMAX];
static int un = 0, rn = 0;
static unsigned int undo_bytes(const Undo* e) { return e->kind == 0 ? (unsigned)e->w * e->h * 4 : (unsigned)e->dw * e->dh * 4 * e->dn; }   // memory used by a step
static void undo_free(Undo* e) {                    // release the memory of one step
    if (e->buf) { if (e->kind == 1) for (int i = 0; i < e->dn; i++) kfree((void*)e->buf[i]); kfree(e->buf); }
    e->buf = 0;
}
static void undo_drop_oldest() { undo_free(&us[0]); for (int i = 1; i < un; i++) us[i - 1] = us[i]; un--; }   // forget the oldest undo step
static void redo_clear() { for (int i = 0; i < rn; i++) undo_free(&rs[i]); rn = 0; }   // a new change makes the redo list meaningless
static void undo_clear_all() { redo_clear(); for (int i = 0; i < un; i++) undo_free(&us[i]); un = 0; }
static void undo_trim() {                           // keep memory use in check but never fewer than 20 steps below the soft limit
    for (;;) {
        unsigned int tot = 0; for (int i = 0; i < un; i++) tot += undo_bytes(&us[i]);
        if (un > 1 && (tot > U_HARD || (tot > U_SOFT && un > 20))) undo_drop_oldest(); else break;
    }
}
static void undo_push(const Undo* e) {              // add a finished step
    redo_clear();
    if (un == UMAX) undo_drop_oldest();
    us[un++] = *e;
    undo_trim();
}
// Allocation that frees old undo steps when memory is short. Returns 0 if even that is not enough.
static void* undo_alloc(unsigned int n) {
    for (;;) {
        void* p = kmalloc(n);
        if (p) return p;
        if (un > 0) undo_drop_oldest(); else if (rn > 0) { undo_free(&rs[--rn]); } else return 0;
    }
}
static int layer_index(int id) { for (int i = 0; i < nl; i++) if (L[i].id == id) return i; return -1; }   // find a layer by its permanent id
// Saves the pixels of rectangle (x,y,w,h) of layer li, taken from src (a picture "stride" pixels wide), as an undo step.
static bool undo_snap(int li, int x, int y, int w, int h, const unsigned int* src, int stride) {
    if (w <= 0 || h <= 0) return false;
    Undo e; e.kind = 0; e.lid = L[li].id; e.x = x; e.y = y; e.w = w; e.h = h; e.dw = e.dh = e.dn = 0;
    e.buf = (unsigned int*)undo_alloc((unsigned)w * h * 4);
    if (!e.buf) { say("Low memory: this step cannot be undone", true); return false; }
    for (int j = 0; j < h; j++) copy_px(e.buf + j * w, src + (y + j) * stride + x, (unsigned)w);
    undo_push(&e);
    return true;
}
static void comp_update(int x0, int y0, int x1, int y1);   // (defined below)
static void view_update(int x0, int y0, int x1, int y1);
static void doc_changed();
static bool aux_ensure(int w, int h);
// Swaps the saved pixels of a step with the live ones. Returns false when the step does not fit the picture any more.
static bool undo_swap(Undo* e) {
    if (e->kind == 0) {
        int li = layer_index(e->lid);
        if (li < 0 || e->x + e->w > cw || e->y + e->h > ch) return false;
        for (int j = 0; j < e->h; j++) {
            unsigned int* a = L[li].px + (e->y + j) * cw + e->x; unsigned int* b = e->buf + j * e->w;
            for (int i = 0; i < e->w; i++) { unsigned int t = a[i]; a[i] = b[i]; b[i] = t; }
        }
        comp_update(e->x, e->y, e->x + e->w, e->y + e->h);
        view_update(e->x, e->y, e->x + e->w, e->y + e->h);
        return true;
    }
    if (e->dn != nl || !aux_ensure(e->dw, e->dh)) return false;
    for (int i = 0; i < nl; i++) { unsigned int* t = L[i].px; L[i].px = (unsigned int*)e->buf[i]; e->buf[i] = (__UINTPTR_TYPE__)t; }
    int t1 = cw, t2 = ch; cw = e->dw; ch = e->dh; e->dw = t1; e->dh = t2;
    doc_changed();
    return true;
}
static void do_undo() {                             // Undo button
    while (un > 0) {
        Undo e = us[--un];
        if (undo_swap(&e)) { if (rn == UMAX) { undo_free(&rs[0]); for (int i = 1; i < rn; i++) rs[i - 1] = rs[i]; rn--; } rs[rn++] = e; modified = true; return; }
        undo_free(&e);                              // that step belongs to something that no longer exists: skip it
    }
    say("Nothing to undo");
}
static void do_redo() {                             // Redo button
    while (rn > 0) {
        Undo e = rs[--rn];
        if (undo_swap(&e)) { if (un == UMAX) undo_drop_oldest(); us[un++] = e; modified = true; return; }
        undo_free(&e);
    }
    say("Nothing to redo");
}
static void undo_drop_docswaps() {                  // adding/removing layers breaks old crop/rotate steps (and everything older): forget them
    int last = -1; for (int i = 0; i < un; i++) if (us[i].kind == 1) last = i;
    while (last >= 0) { undo_drop_oldest(); last--; }
    redo_clear();
}

// ---------------------------------------------------------------- compositing and the view
static int zoom = 100;                              // percent
static int vox = 0, voy = 0;                        // where canvas pixel (0,0) is inside the view
static short xmap[VW], ymap[VH];                    // view column/row -> canvas column/row (-1 = outside the canvas)
static bool aux_ensure(int w, int h) {              // make comp/orig/mask big enough for a w*h canvas
    unsigned int n = (unsigned)w * (unsigned)h;
    if (comp && n <= aux_cap) return true;
    unsigned int* c = (unsigned int*)kmalloc(n * 4); unsigned int* o = (unsigned int*)kmalloc(n * 4); unsigned char* m = (unsigned char*)kmalloc(n);
    if (!c || !o || !m) { kfree(c); kfree(o); kfree(m); say("Out of memory", true); return false; }
    kfree(comp); kfree(orig); kfree(mask);
    comp = c; orig = o; mask = m; aux_cap = n;
    for (unsigned int i = 0; i < n; i++) mask[i] = 0;
    return true;
}
// Mixes all visible layers into comp for the canvas rectangle [x0,x1) x [y0,y1).
static void comp_update(int x0, int y0, int x1, int y1) {
    x0 = imax(x0, 0); y0 = imax(y0, 0); x1 = imin(x1, cw); y1 = imin(y1, ch);
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            int idx = y * cw + x; unsigned int acc = 0;
            for (int i = 0; i < nl; i++) {
                if (!L[i].vis) continue;
                unsigned int s = L[i].px[idx]; int sa = (int)(s >> 24);
                if (!sa) continue;
                int ea = sa * L[i].opa / 100;
                if (ea <= 0) continue;
                acc = blend_px(acc, s, ea, L[i].blend);
            }
            comp[idx] = acc;
        }
    }
}
static void maps_build() {                          // fill xmap/ymap from the zoom and pan
    for (int x = 0; x < VW; x++) { int t = x - vox, c = t < 0 ? -1 : t * 100 / zoom; xmap[x] = (short)(c >= cw ? -1 : c); }
    for (int y = 0; y < VH; y++) { int t = y - voy, c = t < 0 ? -1 : t * 100 / zoom; ymap[y] = (short)(c >= ch ? -1 : c); }
}
// Redraws the part [vx0,vx1) x [vy0,vy1) of the view buffer: zoomed picture over a checkerboard.
static void view_rect(int vx0, int vy0, int vx1, int vy1) {
    vx0 = imax(vx0, 0); vy0 = imax(vy0, 0); vx1 = imin(vx1, VW); vy1 = imin(vy1, VH);
    for (int y = vy0; y < vy1; y++) {
        unsigned int* o = view + y * VW; int cy = ymap[y], u = y - voy;
        if (cy < 0) { for (int x = vx0; x < vx1; x++) o[x] = BGVIEW; continue; }
        const unsigned int* srow = comp + cy * cw;
        for (int x = vx0; x < vx1; x++) {
            int cx = xmap[x];
            if (cx < 0) { o[x] = BGVIEW; continue; }
            unsigned int c = srow[cx], a = c >> 24;
            if (a == 255) { o[x] = c & 0xFFFFFF; continue; }
            unsigned int chk = ((((x - vox) >> 3) + (u >> 3)) & 1) ? 0xB4B4B4 : 0xEAEAEA;
            if (a == 0) { o[x] = chk; continue; }
            unsigned int ia = 255 - a;
            o[x] = ((((c >> 16) & 255) * a + ((chk >> 16) & 255) * ia) / 255) << 16 | ((((c >> 8) & 255) * a + ((chk >> 8) & 255) * ia) / 255) << 8 | (((c & 255) * a + (chk & 255) * ia) / 255);
        }
    }
}
static void view_all() { maps_build(); view_rect(0, 0, VW, VH); }           // redraw the whole view
static void view_update(int x0, int y0, int x1, int y1) {                  // the canvas rectangle changed: redraw those view pixels
    int a = vox + x0 * zoom / 100 - 1, b = vox + (x1 * zoom + 99) / 100 + 1, c = voy + y0 * zoom / 100 - 1, d = voy + (y1 * zoom + 99) / 100 + 1;
    view_rect(a, c, b, d);
}
static int cvw() { return cw * zoom / 100; }        // canvas size on screen
static int cvh() { return ch * zoom / 100; }
static void view_clamp() {                          // never let the picture slide completely out of sight
    vox = clampi(vox, 48 - cvw(), VW - 48); voy = clampi(voy, 48 - cvh(), VH - 48);
}
static void view_center() { vox = (VW - cvw()) / 2; voy = (VH - cvh()) / 2; }
static void view_fit() {                            // zoom so the whole canvas is visible (never above 100%)
    int z = imin((VW - 24) * 100 / cw, (VH - 24) * 100 / ch);
    zoom = clampi(z > 100 ? 100 : z, 25, 800);
    view_center();
}
static const int zsteps[] = { 25, 33, 50, 66, 100, 150, 200, 300, 400, 600, 800 };
// Zooms in (dir=1) or out (dir=-1) one step, keeping canvas point (fx,fy) where it is on screen.
static void zoom_step(int dir, int fx, int fy) {
    int nz = zoom;
    if (dir > 0) { for (int i = 0; i < 11; i++) if (zsteps[i] > zoom) { nz = zsteps[i]; break; } }
    else { for (int i = 10; i >= 0; i--) if (zsteps[i] < zoom) { nz = zsteps[i]; break; } }
    if (nz == zoom) return;
    int sx = vox + fx * zoom / 100, sy = voy + fy * zoom / 100;     // where the point is now on screen
    zoom = nz;
    vox = sx - fx * zoom / 100; voy = sy - fy * zoom / 100;
    if (cvw() <= VW) vox = (VW - cvw()) / 2;
    if (cvh() <= VH) voy = (VH - cvh()) / 2;
    view_clamp(); view_all();
}
static int sel_on = 0, sx0 = 0, sy0 = 0, sx1 = 0, sy1 = 0;   // selection rectangle [sx0,sx1) x [sy0,sy1) in canvas pixels
static void doc_changed() {                         // the canvas size or layers changed as a whole
    sel_on = 0;
    view_fit();
    comp_update(0, 0, cw, ch);
    view_all();
}

// ---------------------------------------------------------------- creating and replacing documents
static void doc_free() {                            // free all layers and clear the history
    for (int i = 0; i < nl; i++) { kfree(L[i].px); L[i].px = 0; }
    nl = 0; undo_clear_all();
}
// Takes ownership of n layer pictures (each w*h pixels from kmalloc) and makes them the new document. meta supplies names/opacity/etc.
static bool doc_install(unsigned int** pxs, const Layer* meta, int n, int w, int h, int active) {
    unsigned int* c = 0; unsigned int* o = 0; unsigned char* m = 0;
    unsigned int cnt = (unsigned)w * h;
    if (cnt > aux_cap || !comp) {                   // need bigger helper buffers
        c = (unsigned int*)kmalloc(cnt * 4); o = (unsigned int*)kmalloc(cnt * 4); m = (unsigned char*)kmalloc(cnt);
        if (!c || !o || !m) { kfree(c); kfree(o); kfree(m); for (int i = 0; i < n; i++) kfree(pxs[i]); say("Out of memory", true); return false; }
        kfree(comp); kfree(orig); kfree(mask);
        comp = c; orig = o; mask = m; aux_cap = cnt;
        for (unsigned int i = 0; i < cnt; i++) mask[i] = 0;
    }
    doc_free();
    for (int i = 0; i < n; i++) { L[i] = meta[i]; L[i].px = pxs[i]; L[i].id = next_id++; }
    nl = n; act = clampi(active, 0, n - 1); cw = w; ch = h;
    modified = false; docpath[0] = 0;
    doc_changed();
    return true;
}
// A fresh canvas of size w*h: bgmode 0 = white, 1 = transparent, 2 = the background colour.
static bool doc_new(int w, int h, int bgmode) {
    unsigned int* p = (unsigned int*)kmalloc((unsigned)w * h * 4);
    if (!p) { say("Out of memory", true); return false; }
    unsigned int c = bgmode == 0 ? 0xFFFFFFFFu : (bgmode == 1 ? 0u : (0xFF000000u | bg));
    for (int i = 0; i < w * h; i++) p[i] = c;
    Layer m; scpy(m.name, "Background", 16); m.vis = 1; m.opa = 100; m.blend = 0; m.px = 0; m.id = 0;
    name_no = 1;
    return doc_install(&p, &m, 1, w, h, 0);
}

// ---------------------------------------------------------------- stroke sessions
// While the mouse is down we paint into mask[] (how strongly each pixel is covered) and then compute
//   layer pixel = orig pixel mixed with the colour by the mask.   orig is a copy of the layer taken when the stroke began.
static bool ss_on = false;
static int bx0, by0, bx1, by1;                      // bounding box of everything changed in this session
static int pb0, pb1, pb2, pb3;                      // ... and of the latest piece (what must be redrawn now)
static int opt_size = 12, opt_hard = 60, opt_opa = 100, opt_tol = 24, opt_shape = 0, opt_tscale = 1, opt_zout = 0;
static unsigned char stamp[100 * 100];              // the round brush tip (strength 0..255 per pixel)
static int st_size = 0, st_hard = -1, st_pencil = -1;
static void box_reset() { bx0 = by0 = 1 << 20; bx1 = by1 = -1; }
static void piece_reset() { pb0 = pb1 = 1 << 20; pb2 = pb3 = -1; }
static void box_add(int x0, int y0, int x1, int y1) {      // grow both bounding boxes
    bx0 = imin(bx0, x0); by0 = imin(by0, y0); bx1 = imax(bx1, x1); by1 = imax(by1, y1);
    pb0 = imin(pb0, x0); pb1 = imin(pb1, y0); pb2 = imax(pb2, x1); pb3 = imax(pb3, y1);
}
static bool ss_begin() {                            // start a session on the active layer
    if (ss_on || nl == 0) return ss_on;
    copy_px(orig, L[act].px, (unsigned)cw * ch);
    box_reset(); piece_reset(); ss_on = true;
    return true;
}
static void mask_clear_box() {                      // set the mask back to 0 inside the bounding box
    if (bx1 < 0) return;
    for (int y = by0; y < by1; y++) for (int x = bx0; x < bx1; x++) mask[y * cw + x] = 0;
}
// Finishes the session. commit=true keeps the result and records an undo step; false puts the old pixels back.
static void ss_end(bool commit) {
    if (!ss_on) return;
    ss_on = false;
    if (bx1 > bx0 && by1 > by0) {
        bx0 = imax(bx0, 0); by0 = imax(by0, 0); bx1 = imin(bx1, cw); by1 = imin(by1, ch);
        if (commit) { undo_snap(act, bx0, by0, bx1 - bx0, by1 - by0, orig, cw); modified = true; }
        else { for (int y = by0; y < by1; y++) copy_px(L[act].px + y * cw + bx0, orig + y * cw + bx0, (unsigned)(bx1 - bx0)); comp_update(bx0, by0, bx1, by1); view_update(bx0, by0, bx1, by1); }
        mask_clear_box();
    }
}
// The area painting is allowed in: the selection, or the whole canvas.
static void clip_area(int* a, int* b, int* c, int* d) { if (sel_on) { *a = sx0; *b = sy0; *c = sx1; *d = sy1; } else { *a = 0; *b = 0; *c = cw; *d = ch; } }
// Builds the round brush tip: size 1..100, hardness 0..100 (100 = crisp edge); pencil = no soft edge at all.
static void stamp_build(int size, int hard, bool pencil) {
    size = clampi(size, 1, 100);
    if (size == st_size && hard == st_hard && (int)pencil == st_pencil) return;
    st_size = size; st_hard = hard; st_pencil = pencil;
    int r16 = size * 8, inner = r16 * hard / 100;      // radius in 1/16 pixel units
    for (int j = 0; j < size; j++) for (int i = 0; i < size; i++) {
        int ux = 2 * i - (size - 1), uy = 2 * j - (size - 1);
        int dd = (int)isqrt((unsigned)((ux * ux + uy * uy) * 64));
        int m;
        if (pencil) m = dd <= r16 ? 255 : 0;
        else if (hard >= 100) m = clampi(r16 - dd, 0, 16) * 255 / 16;
        else if (dd <= inner) m = 255;
        else if (dd >= r16) m = 0;
        else { int t = (r16 - dd) * 255 / (r16 - inner); m = t * t / 255; }
        stamp[j * size + i] = (unsigned char)m;
    }
}
// Puts one brush tip centred on (cx,cy) into the mask (strongest value wins, so overlapping dabs do not add up).
static void dab_mask(int cx, int cy) {
    int S = st_size, x0 = cx - S / 2, y0 = cy - S / 2, a, b, c, d;
    clip_area(&a, &b, &c, &d);
    int ix0 = imax(x0, a), iy0 = imax(y0, b), ix1 = imin(x0 + S, c), iy1 = imin(y0 + S, d);
    if (ix1 <= ix0 || iy1 <= iy0) return;
    for (int y = iy0; y < iy1; y++) for (int x = ix0; x < ix1; x++) {
        unsigned char m = stamp[(y - y0) * S + (x - x0)];
        if (m > mask[y * cw + x]) mask[y * cw + x] = m;
    }
    box_add(ix0, iy0, ix1, iy1);
}
// Draws a chain of tips from (x0,y0) to (x1,y1), close enough together to look like a smooth line.
static void mask_line(int x0, int y0, int x1, int y1, int spacing) {
    int dx = x1 - x0, dy = y1 - y0, dist = (int)isqrt((unsigned)(dx * dx + dy * dy));
    int steps = spacing > 0 ? dist / spacing : dist;
    if (steps < 1) steps = 1;
    for (int t = 0; t <= steps; t++) dab_mask(x0 + dx * t / steps, y0 + dy * t / steps);
}
// Turns mask strength into real pixels over rectangle r: layer = base mixed with colour (or erased when erase is true).
static void mask_apply(int x0, int y0, int x1, int y1, const unsigned int* base, unsigned int col, int opa, bool erase) {
    x0 = imax(x0, 0); y0 = imax(y0, 0); x1 = imin(x1, cw); y1 = imin(y1, ch);
    unsigned int s = 0xFF000000u | col;
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
        int idx = y * cw + x, m = mask[idx];
        if (!m) continue;
        int a = m * opa / 100; unsigned int p = base[idx];
        if (erase) L[act].px[idx] = ((unsigned)((int)(p >> 24) * (255 - a) / 255) << 24) | (p & 0xFFFFFF);
        else L[act].px[idx] = blend_px(p, s, a, 0);
    }
}
// After pixels changed in the canvas rectangle: remix the layers and redraw that bit of the view.
static void refresh(int x0, int y0, int x1, int y1) {
    x0 = imax(x0, 0); y0 = imax(y0, 0); x1 = imin(x1, cw); y1 = imin(y1, ch);
    if (x1 <= x0 || y1 <= y0) return;
    comp_update(x0, y0, x1, y1); view_update(x0, y0, x1, y1);
}
static int last_x, last_y, st_x, st_y, cur_x, cur_y;   // last stroke point, drag start point, current point (canvas pixels)
static int tool = T_BRUSH;
// A brush/pencil/eraser stroke from the last point to (x,y).
static void stroke_to(int x, int y) {
    bool pencil = tool == T_PENCIL, erase = tool == T_ERASER;
    stamp_build(opt_size, pencil ? 100 : opt_hard, pencil);
    piece_reset();
    mask_line(last_x, last_y, x, y, imax(1, st_size / 6));
    last_x = x; last_y = y;
    mask_apply(pb0, pb1, pb2, pb3, orig, fg, opt_opa, erase);
    refresh(pb0, pb1, pb2, pb3);
}
// Does pixel p count as "the same colour" as the seed colour? (tolerance 0..255 per channel)
static bool near_color(unsigned int p, unsigned int seed, int tol) {
    if ((p >> 24) == 0 && (seed >> 24) == 0) return true;
    for (int s = 0; s < 32; s += 8) if (iabs((int)((p >> s) & 255) - (int)((seed >> s) & 255)) > tol) return false;
    return true;
}
// Paint bucket: floods the region of similar colour around (x,y) with the foreground colour (scanline flood fill with an explicit stack).
static void flood_fill(int x, int y) {
    int a, b, c, d; clip_area(&a, &b, &c, &d);
    if (x < a || y < b || x >= c || y >= d) return;
    if (!ss_begin()) return;
    const unsigned int* P = orig; unsigned int seed = P[y * cw + x];
    int tol = opt_tol * 255 / 100;
    const int CAP = 8192;
    int* stk = (int*)kmalloc(CAP * 4);
    if (!stk) { ss_end(false); say("Out of memory", true); return; }
    int sp = 0; stk[sp++] = y * cw + x;
    while (sp > 0) {
        int p = stk[--sp], py = p / cw, px = p % cw;
        if (mask[p] || !near_color(P[p], seed, tol)) continue;
        int l = px, r = px;
        while (l - 1 >= a && !mask[py * cw + l - 1] && near_color(P[py * cw + l - 1], seed, tol)) l--;
        while (r + 1 < c && !mask[py * cw + r + 1] && near_color(P[py * cw + r + 1], seed, tol)) r++;
        for (int i = l; i <= r; i++) mask[py * cw + i] = 255;
        box_add(l, py, r + 1, py + 1);
        for (int dy = -1; dy <= 1; dy += 2) {
            int ny = py + dy; if (ny < b || ny >= d) continue;
            bool run = false;
            for (int i = l; i <= r; i++) {
                bool ok = !mask[ny * cw + i] && near_color(P[ny * cw + i], seed, tol);
                if (ok && !run && sp < CAP) stk[sp++] = ny * cw + i;
                run = ok;
            }
        }
    }
    kfree(stk);
    mask_apply(bx0, by0, bx1, by1, orig, fg, opt_opa, false);
    refresh(bx0, by0, bx1, by1);
    ss_end(true);
}

// ---- shapes: line, rectangle, ellipse. They are redrawn from scratch at every mouse move, so you see exactly the final result.
static void mask_fill_rect(int x0, int y0, int x1, int y1) {   // solid rectangle (inclusive corners) into the mask
    int a, b, c, d; clip_area(&a, &b, &c, &d);
    x0 = imax(x0, a); y0 = imax(y0, b); x1 = imin(x1 + 1, c); y1 = imin(y1 + 1, d);
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) mask[y * cw + x] = 255;
    if (x1 > x0 && y1 > y0) box_add(x0, y0, x1, y1);
}
// Ellipse inside the box (x0,y0)-(x1,y1): filled into the mask, or just its outline drawn with the brush tip.
static void mask_ellipse(int x0, int y0, int x1, int y1, bool fill) {
    int cxx = (x0 + x1) / 2, cyy = (y0 + y1) / 2, rx = (x1 - x0 + 1) / 2, ry = (y1 - y0 + 1) / 2;
    if (rx < 1 || ry < 1) { mask_line(x0, y0, x1, y1, 1); return; }
    int px = 0, py = 0; bool have = false;
    int a, b, c, d; clip_area(&a, &b, &c, &d);
    int step = fill ? 1 : imax(1, st_size / 6);
    for (int j = -ry; ; j += step) {
        if (j > ry) j = ry;
        int hw = rx * (int)isqrt((unsigned)(ry * ry - j * j)) / ry;
        int y = cyy + j;
        if (fill) {
            if (y < b || y >= d) continue;
            int xa = imax(cxx - hw, a), xb = imin(cxx + hw + 1, c);
            for (int x = xa; x < xb; x++) mask[y * cw + x] = 255;
            if (xb > xa) box_add(xa, y, xb, y + 1);
        } else {
            if (have) { mask_line(px, py, cxx + hw, y, 1); mask_line(2 * cxx - px, py, cxx - hw, y, 1); }
            px = cxx + hw; py = y; have = true;
        }
        if (j == ry) break;
    }
    if (!fill) { mask_line(cxx - rx, cyy, cxx - rx, cyy, 1); mask_line(px, py, 2 * cxx - px, py, 1); }
}
static void shape_draw() {                          // (re)draw the current line/rectangle/ellipse for the mouse position cur_x/cur_y
    if (bx1 > bx0) { for (int y = by0; y < by1; y++) copy_px(L[act].px + y * cw + bx0, orig + y * cw + bx0, (unsigned)(bx1 - bx0)); mask_clear_box(); }
    int ob0 = bx0, ob1 = by0, ob2 = bx1, ob3 = by1;
    box_reset(); piece_reset();
    int x0 = imin(st_x, cur_x), y0 = imin(st_y, cur_y), x1 = imax(st_x, cur_x), y1 = imax(st_y, cur_y);
    stamp_build(opt_size, 100, false);
    bool fillit = (tool == T_RECT || tool == T_ELLIPSE) && opt_shape != 0;
    bool stroke = tool == T_LINE || opt_shape != 1;
    if (fillit) {
        if (tool == T_RECT) mask_fill_rect(x0, y0, x1, y1); else mask_ellipse(x0, y0, x1, y1, true);
        int f0 = bx0, f1 = by0, f2 = bx1, f3 = by1;
        mask_apply(f0, f1, f2, f3, orig, opt_shape == 2 ? bg : fg, opt_opa, false);
        if (stroke) mask_clear_box();
    }
    if (stroke) {
        int g0 = bx0, g1 = by0, g2 = bx1, g3 = by1; (void)g0; (void)g1; (void)g2; (void)g3;
        int sp = imax(1, st_size / 6);
        if (tool == T_LINE) mask_line(st_x, st_y, cur_x, cur_y, sp);
        else if (tool == T_RECT) { mask_line(x0, y0, x1, y0, sp); mask_line(x1, y0, x1, y1, sp); mask_line(x1, y1, x0, y1, sp); mask_line(x0, y1, x0, y0, sp); }
        else mask_ellipse(x0, y0, x1, y1, false);
        if (bx1 > bx0) mask_apply(bx0, by0, bx1, by1, fillit ? (const unsigned int*)L[act].px : orig, fg, opt_opa, false);
    }
    // after a fill + stroke the fill's part of the mask is cleared: the box still covers it. Keep the union of old and new for redrawing.
    int r0 = imin(ob0, bx0), r1 = imin(ob1, by0), r2 = imax(ob2, bx1), r3 = imax(ob3, by1);
    refresh(r0, r1, r2, r3);
}

// ---------------------------------------------------------------- text tool
#define TXT_MAX 160
static bool txt_on = false;
static int txt_x, txt_y, txt_len;
static char txt[TXT_MAX + 1];
// Draws the typed text into the mask (8x16 font, scaled by opt_tscale) and onto the layer, replacing what was drawn before.
static void text_redraw() {
    if (!txt_on) return;
    if (bx1 > bx0) { for (int y = by0; y < by1; y++) copy_px(L[act].px + y * cw + bx0, orig + y * cw + bx0, (unsigned)(bx1 - bx0)); mask_clear_box(); }
    int o0 = bx0, o1 = by0, o2 = bx1, o3 = by1;
    box_reset(); piece_reset();
    int s = opt_tscale, a, b, c, d, col = 0, row = 0;
    clip_area(&a, &b, &c, &d);
    for (int i = 0; i < txt_len; i++) {
        unsigned char chr = (unsigned char)txt[i];
        if (chr == 10) { col = 0; row++; continue; }
        if (chr >= 32 && chr < 127) {
            const unsigned char* g = gfx_font_aa_reg + (chr - 32) * 64;
            for (int r = 0; r < 16; r++) for (int q = 0; q < 8; q++) {
                int al = ((q & 1) ? (g[r * 4 + (q >> 1)] & 15) : (g[r * 4 + (q >> 1)] >> 4)) * 17;
                if (!al) continue;
                for (int dy = 0; dy < s; dy++) for (int dx = 0; dx < s; dx++) {
                    int x = txt_x + (col * 8 + q) * s + dx, y = txt_y + (row * 16 + r) * s + dy;
                    if (x < a || y < b || x >= c || y >= d) continue;
                    if (al > mask[y * cw + x]) mask[y * cw + x] = (unsigned char)al;
                }
            }
        }
        col++;
    }
    if (txt_len) {
        int w = 0, mxc = 0; for (int i = 0; i < txt_len; i++) { if (txt[i] == 10) { mxc = imax(mxc, w); w = 0; } else w++; } mxc = imax(mxc, w);
        box_add(imax(txt_x, a), imax(txt_y, b), imin(txt_x + mxc * 8 * s + 1, c), imin(txt_y + (row + 1) * 16 * s + 1, d));
    }
    if (bx1 > bx0) mask_apply(bx0, by0, bx1, by1, orig, fg, opt_opa, false);
    refresh(imin(o0, bx0), imin(o1, by0), imax(o2, bx1), imax(o3, by1));
}
static void text_end(bool commit) {                 // finish typing: keep the text (commit) or throw it away
    if (!txt_on) return;
    txt_on = false; txt_len = 0;
    ss_end(commit);
}
static void text_begin(int x, int y) {              // click with the text tool: start a new text at that point
    text_end(true);
    if (!L[act].vis) { say("The layer is hidden", true); return; }
    if (!ss_begin()) return;
    txt_on = true; txt_x = x; txt_y = y; txt_len = 0; txt[0] = 0;
}

// ---------------------------------------------------------------- selection helpers
// The rectangle an effect should work on: the selection, or the whole canvas.
static void op_rect(int* x0, int* y0, int* x1, int* y1) { clip_area(x0, y0, x1, y1); }
static void sel_set(int x0, int y0, int x1, int y1) {   // make a selection (clamped to the canvas); empty = none
    x0 = clampi(x0, 0, cw); x1 = clampi(x1, 0, cw); y0 = clampi(y0, 0, ch); y1 = clampi(y1, 0, ch);
    if (x1 < x0) { int t = x0; x0 = x1; x1 = t; }
    if (y1 < y0) { int t = y0; y0 = y1; y1 = t; }
    sel_on = (x1 - x0 >= 1 && y1 - y0 >= 1); sx0 = x0; sy0 = y0; sx1 = x1; sy1 = y1;
}
// Runs an effect on the selection / layer and records undo. Returns false if the layer is hidden or memory ran out.
static bool apply_fx(int fx, int a, int b, int c) {
    text_end(true);
    int x0, y0, x1, y1; op_rect(&x0, &y0, &x1, &y1);
    undo_snap(act, x0, y0, x1 - x0, y1 - y0, L[act].px, cw);
    if (!fx_run(fx, L[act].px, cw, x0, y0, x1 - x0, y1 - y0, a, b, c)) { say("Out of memory", true); return false; }
    modified = true;
    refresh(x0, y0, x1, y1);
    return true;
}
static void sel_clear_pixels() {                    // Delete key / Edit > Clear: make the selection transparent
    text_end(true);
    int x0, y0, x1, y1; op_rect(&x0, &y0, &x1, &y1);
    undo_snap(act, x0, y0, x1 - x0, y1 - y0, L[act].px, cw);
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) L[act].px[y * cw + x] = 0;
    modified = true; refresh(x0, y0, x1, y1);
}
static void sel_fill_fg() {                         // Edit > Fill with foreground
    text_end(true);
    int x0, y0, x1, y1; op_rect(&x0, &y0, &x1, &y1);
    undo_snap(act, x0, y0, x1 - x0, y1 - y0, L[act].px, cw);
    for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) L[act].px[y * cw + x] = 0xFF000000u | fg;
    modified = true; refresh(x0, y0, x1, y1);
}

// ---- move tool: lifts the selected pixels (or the whole layer) and drags them
static unsigned int* mv_buf = 0;                    // the lifted pixels
static int mv_x, mv_y, mv_w, mv_h, mv_dx, mv_dy;    // where they came from and the current offset
static bool mv_sel = false;
static void move_begin(int x, int y) {              // mouse down with the Move tool
    text_end(true);
    if (!ss_begin()) return;
    int x0, y0, x1, y1; mv_sel = sel_on; op_rect(&x0, &y0, &x1, &y1);
    mv_x = x0; mv_y = y0; mv_w = x1 - x0; mv_h = y1 - y0; mv_dx = mv_dy = 0; st_x = x; st_y = y;
    mv_buf = (unsigned int*)kmalloc((unsigned)mv_w * mv_h * 4);
    if (!mv_buf) { ss_end(false); say("Out of memory", true); return; }
    for (int j = 0; j < mv_h; j++) copy_px(mv_buf + j * mv_w, orig + (mv_y + j) * cw + mv_x, (unsigned)mv_w);
}
static void move_to(int x, int y) {                 // dragging: redraw the layer with the lifted pixels at the new place
    if (!mv_buf) return;
    int nx = x - st_x, ny = y - st_y;
    if (nx == mv_dx && ny == mv_dy) return;
    int ob0 = bx0, ob1 = by0, ob2 = bx1, ob3 = by1;
    mv_dx = nx; mv_dy = ny;
    if (bx1 > bx0) for (int j = by0; j < by1; j++) copy_px(L[act].px + j * cw + bx0, orig + j * cw + bx0, (unsigned)(bx1 - bx0));
    for (int j = 0; j < mv_h; j++) for (int i = 0; i < mv_w; i++) L[act].px[(mv_y + j) * cw + mv_x + i] = 0;
    box_reset();
    box_add(mv_x, mv_y, mv_x + mv_w, mv_y + mv_h);
    int dx0 = mv_x + nx, dy0 = mv_y + ny;
    for (int j = 0; j < mv_h; j++) {
        int yy = dy0 + j; if (yy < 0 || yy >= ch) continue;
        for (int i = 0; i < mv_w; i++) {
            int xx = dx0 + i; if (xx < 0 || xx >= cw) continue;
            unsigned int s = mv_buf[j * mv_w + i];
            L[act].px[yy * cw + xx] = blend_px(L[act].px[yy * cw + xx], s, (int)(s >> 24), 0);
        }
    }
    box_add(imax(dx0, 0), imax(dy0, 0), imin(dx0 + mv_w, cw), imin(dy0 + mv_h, ch));
    refresh(imin(ob0, bx0), imin(ob1, by0), imax(ob2, bx1), imax(ob3, by1));
}
static void move_end() {                            // mouse up: keep the move
    if (!mv_buf) { ss_end(false); return; }
    kfree(mv_buf); mv_buf = 0;
    if (mv_sel) sel_set(mv_x + mv_dx, mv_y + mv_dy, mv_x + mv_dx + mv_w, mv_y + mv_dy + mv_h);
    if (mv_dx || mv_dy) ss_end(true); else ss_end(false);
}

// ---------------------------------------------------------------- whole-picture changes: crop and rotate (undo swaps the old layer buffers back)
// Gives every layer a new picture. np[i] must be allocated by the caller; the old ones go into one undo step.
static void docswap_commit(unsigned int** np, int nw, int nh) {
    Undo e; e.kind = 1; e.lid = 0; e.x = e.y = e.w = e.h = 0; e.dw = cw; e.dh = ch; e.dn = nl;
    e.buf = (unsigned int*)kmalloc((unsigned)nl * 4);
    if (!e.buf) {                                   // cannot remember the old pictures: free them and forget the history
        for (int i = 0; i < nl; i++) { kfree(L[i].px); L[i].px = np[i]; }
        undo_clear_all();
    } else {
        for (int i = 0; i < nl; i++) { e.buf[i] = (__UINTPTR_TYPE__)L[i].px; L[i].px = np[i]; }
        undo_push(&e);
    }
    cw = nw; ch = nh; modified = true;
    doc_changed();
}
static void do_crop() {                             // crop the picture to the selection
    text_end(true);
    if (!sel_on) { say("Select an area first (Select or Crop tool)"); return; }
    int x0 = sx0, y0 = sy0, w = sx1 - sx0, h = sy1 - sy0;
    if (!aux_ensure(w, h)) return;
    unsigned int* np[MAXL]; int got = 0;
    for (int i = 0; i < nl; i++) { np[i] = (unsigned int*)kmalloc((unsigned)w * h * 4); if (!np[i]) break; got++; }
    if (got < nl) { for (int i = 0; i < got; i++) kfree(np[i]); say("Out of memory", true); return; }
    for (int i = 0; i < nl; i++) for (int j = 0; j < h; j++) copy_px(np[i] + j * w, L[i].px + (y0 + j) * cw + x0, (unsigned)w);
    docswap_commit(np, w, h);
    say("Cropped");
}
static void do_rotate(bool cwise) {                 // turn the whole picture 90 degrees
    text_end(true);
    unsigned int* np[MAXL]; int got = 0;
    for (int i = 0; i < nl; i++) { np[i] = (unsigned int*)kmalloc((unsigned)cw * ch * 4); if (!np[i]) break; got++; }
    if (got < nl) { for (int i = 0; i < got; i++) kfree(np[i]); say("Out of memory", true); return; }
    for (int i = 0; i < nl; i++)
        for (int y = 0; y < ch; y++) for (int x = 0; x < cw; x++) {
            int nx = cwise ? ch - 1 - y : y, ny = cwise ? x : cw - 1 - x;   // the new picture is ch wide and cw tall
            np[i][ny * ch + nx] = L[i].px[y * cw + x];
        }
    docswap_commit(np, ch, cw);
    say(cwise ? "Rotated clockwise" : "Rotated counter-clockwise");
}

// ---------------------------------------------------------------- layers
static void layer_name_default(char* o) { scpy(o, "Layer ", 16); num(o + 6, ++name_no); }   // "Layer 2", "Layer 3" ...
static void layer_add() {                           // new empty layer above the active one
    text_end(true);
    if (nl >= MAXL) { say("At most 8 layers", true); return; }
    unsigned int* p = (unsigned int*)kmalloc((unsigned)cw * ch * 4);
    if (!p) { say("Out of memory", true); return; }
    for (int i = 0; i < cw * ch; i++) p[i] = 0;
    for (int i = nl; i > act + 1; i--) L[i] = L[i - 1];
    act++; nl++;
    L[act].px = p; layer_name_default(L[act].name); L[act].vis = 1; L[act].opa = 100; L[act].blend = 0; L[act].id = next_id++;
    undo_drop_docswaps(); modified = true;
}
static void layer_dup() {                           // copy of the active layer, placed above it
    text_end(true);
    if (nl >= MAXL) { say("At most 8 layers", true); return; }
    unsigned int* p = (unsigned int*)kmalloc((unsigned)cw * ch * 4);
    if (!p) { say("Out of memory", true); return; }
    copy_px(p, L[act].px, (unsigned)cw * ch);
    Layer src = L[act];
    for (int i = nl; i > act + 1; i--) L[i] = L[i - 1];
    act++; nl++;
    L[act] = src; L[act].px = p; L[act].id = next_id++;
    int l = slen(src.name); if (l > 9) l = 9; scpy(L[act].name, src.name, l + 1); scpy(L[act].name + l, " copy", 16 - l);
    undo_drop_docswaps(); modified = true;
    comp_update(0, 0, cw, ch); view_all();
}
static void layer_del() {                           // delete the active layer (one must stay)
    text_end(true);
    if (nl <= 1) { say("A picture needs at least one layer", true); return; }
    kfree(L[act].px);
    for (int i = act; i < nl - 1; i++) L[i] = L[i + 1];
    nl--; if (act >= nl) act = nl - 1;
    undo_drop_docswaps(); modified = true;
    comp_update(0, 0, cw, ch); view_all();
}
static void layer_move(int d) {                     // d=+1 up (towards the front), -1 down
    text_end(true);
    int t = act + d; if (t < 0 || t >= nl) return;
    Layer tmp = L[act]; L[act] = L[t]; L[t] = tmp; act = t;
    modified = true; comp_update(0, 0, cw, ch); view_all();
}
static void layer_merge_down() {                    // mix the active layer into the one below it
    text_end(true);
    if (act == 0) { say("There is no layer below", true); return; }
    unsigned int* d = L[act - 1].px; const unsigned int* s = L[act].px;
    for (int i = 0; i < cw * ch; i++) { int ea = (int)(s[i] >> 24) * L[act].opa / 100; if (L[act].vis && ea > 0) d[i] = blend_px(d[i], s[i], ea, L[act].blend); }
    kfree(L[act].px);
    for (int i = act; i < nl - 1; i++) L[i] = L[i + 1];
    nl--; act--;
    undo_clear_all(); modified = true;
    comp_update(0, 0, cw, ch); view_all();
    say("Merged down (history cleared)");
}

// ---------------------------------------------------------------- dialogs: shared state
enum { D_NONE, D_NEW, D_OPEN, D_SAVE, D_ADJ, D_PROMPT };
static int dlg = D_NONE;
// "New picture" dialog
static const short presets[8][2] = { { 320, 240 }, { 640, 480 }, { 800, 600 }, { 1024, 768 }, { 512, 512 }, { 256, 256 }, { 1024, 576 }, { 400, 400 } };
static int nw_preset = 2, nw_bg = 0;
// file dialog (open / save)
static FatEntry* fe = 0;                            // entries of the current folder (kmalloc'ed while the dialog is open)
static short fidx[134];                             // what is shown: -1 = ".." row, else index into fe
static int fcnt = 0, fscroll = 0, fsel = -1, fdep = 0, ffmt = 0;
static unsigned int fdir[8];                        // folder clusters from the root down to the current folder
static char fdname[8][64], fname[48];
#define FROWS 11
// adjust dialog (brightness, blur ...)
static int adj_kind = 0, adj_v[3], adj_live = 1;
static int adj_x0, adj_y0, adj_x1, adj_y1;          // rectangle being adjusted
static const char* const adj_title[6] = { "Brightness / Contrast", "Hue / Saturation", "Threshold", "Posterize", "Box blur", "Gaussian blur" };
static const char* const adj_lab[6][3] = { { "Brightness", "Contrast", 0 }, { "Hue", "Saturation", "Lightness" }, { "Level", 0, 0 }, { "Levels", 0, 0 }, { "Radius", 0, 0 }, { "Radius", 0, 0 } };
static const short adj_min[6][3] = { { -100, -100, 0 }, { -180, -100, -100 }, { 0, 0, 0 }, { 2, 0, 0 }, { 1, 0, 0 }, { 1, 0, 0 } };
static const short adj_max[6][3] = { { 100, 100, 0 }, { 180, 100, 100 }, { 255, 0, 0 }, { 16, 0, 0 }, { 20, 0, 0 }, { 16, 0, 0 } };
static const short adj_def[6][3] = { { 0, 0, 0 }, { 0, 0, 0 }, { 128, 0, 0 }, { 4, 0, 0 }, { 2, 0, 0 }, { 3, 0, 0 } };
static const unsigned char adj_fx[6] = { FX_BRIGHT, FX_HUESAT, FX_THRESH, FX_POSTER, FX_BOX, FX_GAUSS };
// text prompt (rename layer / hex colour)
static int pkind = 0, plen = 0;
static char pbuf[40];

static int fcmp(const char* a, const char* b) { while (*a && lowc(*a) == lowc(*b)) { a++; b++; } return (unsigned char)lowc(*a) - (unsigned char)lowc(*b); }   // compare names ignoring case
// Is this file a kind the dialog should list? (open: all picture kinds, save: only our own two formats)
static bool ext_ok(const char* n, int mode) {
    if (has_ext(n, ".png") || has_ext(n, ".xlp")) return true;
    return mode == D_OPEN && (has_ext(n, ".bmp") || has_ext(n, ".jpg") || has_ext(n, ".jpeg"));
}
static unsigned int fcur() { return fdep ? fdir[fdep - 1] : fat_root(); }   // cluster of the folder being shown
// Reads the current folder and builds the sorted list: ".." first, then folders, then files.
static void fl_load() {
    if (!fe) fe = (FatEntry*)kmalloc(128 * sizeof(FatEntry));
    int n = fe ? fat_list(fcur(), fe, 128) : 0;
    fcnt = 0; fscroll = 0; fsel = -1;
    if (fdep > 0) fidx[fcnt++] = -1;
    for (int pass = 0; pass < 2; pass++) {
        int start = fcnt;
        for (int i = 0; i < n && fcnt < 132; i++) {
            bool dir = (fe[i].attr & FAT_DIR) != 0;
            if (pass == 0 ? dir : (!dir && ext_ok(fe[i].name, dlg))) fidx[fcnt++] = (short)i;
        }
        for (int i = start + 1; i < fcnt; i++) { short v = fidx[i]; int j = i - 1; while (j >= start && fcmp(fe[fidx[j]].name, fe[v].name) > 0) { fidx[j + 1] = fidx[j]; j--; } fidx[j + 1] = v; }
    }
}
static void build_path(char* out, const char* name) {   // "/Pictures/name.png" from the folder stack
    int l = 0; out[l++] = '/';
    for (int d = 0; d < fdep; d++) { for (int i = 0; fdname[d][i] && l < 100; i++) out[l++] = fdname[d][i]; out[l++] = '/'; }
    scpy(out + l, name, 128 - l);
}
static void file_dialog_open(int mode) {            // show the Open (D_OPEN) or Save (D_SAVE) dialog
    text_end(true);
    dlg = mode; fdep = 0; fname[0] = 0;
    FatEntry d;
    if (fat_ok() && fat_resolve("/Pictures", &d) && (d.attr & FAT_DIR)) { fdir[0] = d.cluster; scpy(fdname[0], "Pictures", 64); fdep = 1; }
    if (mode == D_SAVE) { scpy(fname, docpath[0] ? "" : "picture", 48); if (fname[0]) { int l = slen(fname); scpy(fname + l, ffmt ? ".xlp" : ".png", 48 - l); } }
    if (fat_ok()) fl_load(); else { fcnt = 0; say("No data drive", true); }
}
static void file_dialog_close() { dlg = D_NONE; kfree(fe); fe = 0; }

// ---------------------------------------------------------------- loading pictures
static unsigned int rd32le(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned)p[3] << 24); }   // little-endian number from 4 bytes
static void put32le(unsigned char* p, unsigned int v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24); }   // ... and back
// Decodes an uncompressed BMP (8, 24 or 32 bits). Returns pixels from kmalloc (0xAARRGGBB) or 0.
static unsigned int* bmp_decode(const unsigned char* d, unsigned int n, int* pw, int* ph) {
    if (n < 54 || d[0] != 'B' || d[1] != 'M') return 0;
    unsigned int off = rd32le(d + 10), dib = rd32le(d + 14);
    int w = (int)rd32le(d + 18), h = (int)rd32le(d + 22), bpp = d[28] | (d[29] << 8);
    unsigned int comp_ = rd32le(d + 30), colors = rd32le(d + 46);
    bool top = h < 0; if (h < 0) h = -h;
    if (dib < 40 || w <= 0 || h <= 0 || w > 4096 || h > 4096 || (comp_ != 0 && !(comp_ == 3 && bpp == 32))) return 0;
    if (bpp != 8 && bpp != 24 && bpp != 32) return 0;
    unsigned int stride = (((unsigned)w * (unsigned)bpp + 31) / 32) * 4;
    if (off > n || stride * (unsigned)h > n - off) return 0;
    if (bpp == 8) { if (colors == 0) colors = 256; if (colors > 256 || (unsigned long long)14 + dib + (unsigned long long)colors * 4 > n) return 0; }
    unsigned int* o = (unsigned int*)kmalloc((unsigned)w * h * 4);
    if (!o) return 0;
    const unsigned char* pal = d + 14 + dib;
    for (int y = 0; y < h; y++) {
        const unsigned char* row = d + off + stride * (unsigned)(top ? y : h - 1 - y);
        for (int x = 0; x < w; x++) {
            unsigned int r, g, b;
            if (bpp == 8) { unsigned i = row[x]; if (i >= colors) i = 0; b = pal[i * 4]; g = pal[i * 4 + 1]; r = pal[i * 4 + 2]; }
            else { b = row[x * (bpp / 8)]; g = row[x * (bpp / 8) + 1]; r = row[x * (bpp / 8) + 2]; }
            o[y * w + x] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
    *pw = w; *ph = h;
    return o;
}
// Finds the picture size inside a JPEG file by walking its markers.
static bool jpeg_size(const unsigned char* d, unsigned int n, int* w, int* h) {
    unsigned int i = 2;
    while (i + 9 < n) {
        if (d[i] != 0xFF) { i++; continue; }
        unsigned char m = d[i + 1];
        if (m == 0xFF) { i++; continue; }
        if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { i += 2; continue; }
        unsigned int len = (d[i + 2] << 8) | d[i + 3];
        if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) { *h = (d[i + 5] << 8) | d[i + 6]; *w = (d[i + 7] << 8) | d[i + 8]; return *w > 0 && *h > 0; }
        i += 2 + len;
    }
    return false;
}
static unsigned int* jpeg_load(const unsigned char* d, unsigned int n, int* pw, int* ph) {
    int w, h;
    if (!jpeg_size(d, n, &w, &h) || w > 4096 || h > 4096 || (unsigned)w * h > 4u * 1024 * 1024) return 0;
    unsigned int* o = (unsigned int*)kmalloc((unsigned)w * h * 4);
    if (!o) return 0;
    int jw = 0, jh = 0;
    if (!jpeg_decode(d, n, o, w, w, h, &jw, &jh) || jw < 1 || jh < 1) { kfree(o); return 0; }
    for (int y = 0; y < jh; y++) for (int x = 0; x < jw; x++) o[y * jw + x] = 0xFF000000u | (o[y * w + x] & 0xFFFFFF);   // (rows are compacted when the width differs)
    *pw = jw; *ph = jh;
    return o;
}
// Shrinks a big picture so it fits the biggest canvas (average of the source pixels under each new pixel). Frees the old one.
static unsigned int* fit_canvas(unsigned int* px, int* pw, int* ph) {
    int w = *pw, h = *ph;
    if (w <= MAXW && h <= MAXH) return px;
    int nw, nh;
    if ((long)w * MAXH > (long)h * MAXW) { nw = MAXW; nh = imax(1, h * MAXW / w); } else { nh = MAXH; nw = imax(1, w * MAXH / h); }
    unsigned int* o = (unsigned int*)kmalloc((unsigned)nw * nh * 4);
    if (!o) { kfree(px); return 0; }
    for (int y = 0; y < nh; y++) {
        int y0 = y * h / nh, y1 = imax(y0 + 1, (y + 1) * h / nh);
        for (int x = 0; x < nw; x++) {
            int x0 = x * w / nw, x1 = imax(x0 + 1, (x + 1) * w / nw);
            unsigned int a = 0, r = 0, g = 0, b = 0, cnt = 0;
            for (int yy = y0; yy < y1; yy++) for (int xx = x0; xx < x1; xx++) { unsigned int c = px[yy * w + xx]; a += c >> 24; r += (c >> 16) & 255; g += (c >> 8) & 255; b += c & 255; cnt++; }
            o[y * nw + x] = ((a / cnt) << 24) | ((r / cnt) << 16) | ((g / cnt) << 8) | (b / cnt);
        }
    }
    kfree(px); *pw = nw; *ph = nh;
    return o;
}
// RLE for the .xlp format: control byte c < 128 = "c+1 different pixels follow", c >= 128 = "the next pixel repeats c-127 times".
static unsigned int rle_enc(const unsigned int* s, unsigned int n, unsigned char* out) {
    unsigned int i = 0, o = 0;
    while (i < n) {
        unsigned int j = i + 1;
        while (j < n && j - i < 128 && s[j] == s[i]) j++;
        if (j - i >= 3) { out[o++] = (unsigned char)(127 + (j - i)); put32le(out + o, s[i]); o += 4; i = j; }
        else {
            unsigned int k = i;
            while (k < n && k - i < 128) { if (k + 2 < n && s[k] == s[k + 1] && s[k] == s[k + 2]) break; k++; }
            if (k == i) k = i + 1;
            out[o++] = (unsigned char)(k - i - 1);
            for (unsigned int q = i; q < k; q++) { put32le(out + o, s[q]); o += 4; }
            i = k;
        }
    }
    return o;
}
// Decodes RLE data into exactly n pixels. Every read and write is bounds-checked. Returns false if the data is damaged.
static bool rle_dec(const unsigned char* in, unsigned int len, unsigned int* out, unsigned int n) {
    unsigned int i = 0, o = 0;
    while (o < n) {
        if (i >= len) return false;
        unsigned int c = in[i++];
        if (c < 128) {
            unsigned int cnt = c + 1;
            if (cnt > n - o || (len - i) / 4 < cnt) return false;
            for (unsigned int q = 0; q < cnt; q++) { out[o++] = rd32le(in + i); i += 4; }
        } else {
            unsigned int cnt = c - 127;
            if (cnt > n - o || len - i < 4) return false;
            unsigned int v = rd32le(in + i); i += 4;
            for (unsigned int q = 0; q < cnt; q++) out[o++] = v;
        }
    }
    return i == len;
}
// Loads a native .xlp file (layers + settings). The file is untrusted, so sizes are checked before anything is allocated.
static bool xlp_load(const unsigned char* d, unsigned int n) {
    if (n < 16 || d[0] != 'X' || d[1] != 'L' || d[2] != 'P' || d[3] != '1') return false;
    int w = d[4] | (d[5] << 8), h = d[6] | (d[7] << 8), cnt = d[8], active = d[9];
    if (w < 1 || h < 1 || w > MAXW || h > MAXH || cnt < 1 || cnt > MAXL) return false;
    unsigned int pos = 16, np = (unsigned)w * h;
    unsigned int* pxs[MAXL]; Layer meta[MAXL]; int got = 0; bool ok = true;
    for (int i = 0; i < cnt && ok; i++) {
        if (n - pos < 24 || pos > n) { ok = false; break; }
        for (int k = 0; k < 15; k++) meta[i].name[k] = (char)d[pos + k]; meta[i].name[15] = 0;
        meta[i].vis = d[pos + 16] ? 1 : 0; meta[i].opa = clampi(d[pos + 17], 0, 100); meta[i].blend = clampi(d[pos + 18], 0, 3); meta[i].px = 0; meta[i].id = 0;
        int enc = d[pos + 19]; unsigned int dl = rd32le(d + pos + 20);
        pos += 24;
        if (dl > n - pos || (enc != 0 && enc != 1) || (enc == 0 && dl != np * 4)) { ok = false; break; }
        pxs[i] = (unsigned int*)kmalloc(np * 4);
        if (!pxs[i]) { ok = false; break; }
        got++;
        if (enc == 0) { for (unsigned int q = 0; q < np; q++) pxs[i][q] = rd32le(d + pos + q * 4); }
        else if (!rle_dec(d + pos, dl, pxs[i], np)) ok = false;
        pos += dl;
    }
    if (!ok) { for (int i = 0; i < got; i++) kfree(pxs[i]); return false; }
    return doc_install(pxs, meta, cnt, w, h, active);
}
// Opens a picture file of the data drive: PNG, JPEG, BMP or XLP.
static void open_picture(const FatEntry& e, const char* path) {
    if (e.size < 8 || e.size > 24u * 1024 * 1024) { say("File is empty or too big", true); return; }
    unsigned char* buf = (unsigned char*)kmalloc(e.size + 8);
    if (!buf) { say("Out of memory", true); return; }
    FatCursor c = { 0, 0, 0 };
    if (fat_read(&c, e.cluster, e.size, 0, buf, e.size) != (int)e.size) { kfree(buf); say("Could not read the file", true); return; }
    int w = 0, h = 0; unsigned int* px = 0; bool ok = false;
    if (buf[0] == 'X' && buf[1] == 'L' && buf[2] == 'P') ok = xlp_load(buf, e.size);
    else {
        if (buf[0] == 0x89 && buf[1] == 'P') { px = png_decode(buf, e.size, &w, &h); if (!px) say(png_error()[0] ? png_error() : "Cannot read this PNG", true); }
        else if (buf[0] == 0xFF && buf[1] == 0xD8) { px = jpeg_load(buf, e.size, &w, &h); if (!px) say("Cannot read this JPEG (progressive or too big)", true); }
        else { px = bmp_decode(buf, e.size, &w, &h); if (!px) say("Not a picture Photo Lab can open", true); }
        if (px) {
            bool scaled = w > MAXW || h > MAXH;
            px = fit_canvas(px, &w, &h);
            if (!px) say("Out of memory", true);
            else { Layer m; scpy(m.name, "Background", 16); m.vis = 1; m.opa = 100; m.blend = 0; m.px = 0; m.id = 0; ok = doc_install(&px, &m, 1, w, h, 0); if (ok && scaled) say("Opened (scaled down to fit 1024 x 768)"); }
        }
    }
    kfree(buf);
    if (ok) { scpy(docpath, path, 128); if (!msg[0] || !msg_err) { if (!has_ext(path, ".xlp") && msg[0] == 0) say("Opened"); } }
}

// ---------------------------------------------------------------- saving pictures
// Opens a file for streaming writes given its full path ("/Pictures/a.png").
static bool open_writer(const char* path, FatWriter* w) {
    int cut = slen(path); while (cut > 0 && path[cut - 1] != '/') cut--;
    char folder[128]; int fl = cut > 1 ? cut - 1 : 1;
    if (fl > 127) return false;
    for (int i = 0; i < fl; i++) folder[i] = path[i];
    folder[fl] = 0;
    if (cut == 0) { folder[0] = '/'; folder[1] = 0; }
    FatEntry d;
    if (!fat_resolve(folder, &d) || !(d.attr & FAT_DIR)) return false;
    return fat_wopen(d.cluster, path + cut, w);
}
static bool save_png(const char* path) {            // the flattened picture (all visible layers, transparency kept) as a PNG
    unsigned int n = 0;
    unsigned char* d = png_encode(comp, cw, ch, &n);
    if (!d) { say("Could not make the PNG (out of memory?)", true); return false; }
    bool ok = fat_write_file(path, d, n);
    kfree(d);
    if (!ok) { say("Could not save (is the name allowed?)", true); return false; }
    say("Saved PNG"); return true;
}
static bool save_xlp(const char* path) {            // all layers in the native .xlp format (RLE packed)
    FatWriter w;
    if (!open_writer(path, &w)) { say("Could not save (is the name allowed?)", true); return false; }
    unsigned char hd[16] = { 'X', 'L', 'P', '1', (unsigned char)cw, (unsigned char)(cw >> 8), (unsigned char)ch, (unsigned char)(ch >> 8), (unsigned char)nl, (unsigned char)act, 0, 0, 0, 0, 0, 0 };
    bool ok = fat_wwrite(&w, hd, 16);
    unsigned int np = (unsigned)cw * ch;
    unsigned char* tmp = (unsigned char*)kmalloc(np * 4 + np / 64 + 16);
    if (!tmp) ok = false;
    for (int i = 0; i < nl && ok; i++) {
        unsigned int len = rle_enc(L[i].px, np, tmp);
        unsigned char lh[24]; for (int k = 0; k < 24; k++) lh[k] = 0;
        for (int k = 0; k < 15 && L[i].name[k]; k++) lh[k] = (unsigned char)L[i].name[k];
        lh[16] = (unsigned char)L[i].vis; lh[17] = (unsigned char)L[i].opa; lh[18] = (unsigned char)L[i].blend;
        const unsigned char* data = tmp;
        if (len >= np * 4) { lh[19] = 0; len = np * 4; for (unsigned int q = 0; q < np; q++) put32le(tmp + q * 4, L[i].px[q]); } else lh[19] = 1;
        put32le(lh + 20, len);
        ok = fat_wwrite(&w, lh, 24) && fat_wwrite(&w, data, len);
    }
    kfree(tmp);
    if (!fat_wclose(&w)) ok = false;
    say(ok ? "Saved layers (.xlp)" : "Could not save the file", !ok);
    return ok;
}
// Save button: writes to the file the picture came from / was last saved to, or asks for a name.
static void do_save() {
    text_end(true);
    if (docpath[0] && (has_ext(docpath, ".png") || has_ext(docpath, ".xlp"))) { if (has_ext(docpath, ".png") ? save_png(docpath) : save_xlp(docpath)) modified = false; }
    else file_dialog_open(D_SAVE);
}
// Open / Save button inside the file dialog.
static void file_dialog_go() {
    if (!fname[0] && fsel >= 0 && fidx[fsel] >= 0) scpy(fname, fe[fidx[fsel]].name, 48);
    if (!fname[0]) return;
    char path[128];
    if (dlg == D_OPEN) {
        int found = -1; for (int i = 0; i < fcnt; i++) if (fidx[i] >= 0 && fcmp(fe[fidx[i]].name, fname) == 0) found = fidx[i];
        if (found < 0 || (fe[found].attr & FAT_DIR)) { say("Pick a picture from the list", true); return; }
        build_path(path, fe[found].name);
        FatEntry e = fe[found];
        file_dialog_close();
        open_picture(e, path);
    } else {
        char nm[48]; scpy(nm, fname, 48);
        const char* ext = ffmt ? ".xlp" : ".png";
        if (!has_ext(nm, ext)) { int l = slen(nm); if (l > 43) l = 43; scpy(nm + l, ext, 48 - l); }
        if (!fat_name_valid(nm)) { say("That file name is not allowed", true); return; }
        build_path(path, nm);
        file_dialog_close();
        if (ffmt ? save_xlp(path) : save_png(path)) { scpy(docpath, path, 128); modified = false; }
    }
}

// ---- adjust dialog: live preview works by putting the saved pixels back and applying the effect again
static void adj_preview() {
    Undo* e = &us[un - 1];
    for (int j = 0; j < e->h; j++) copy_px(L[act].px + (e->y + j) * cw + e->x, e->buf + j * e->w, (unsigned)e->w);
    fx_run(adj_fx[adj_kind], L[act].px, cw, adj_x0, adj_y0, adj_x1 - adj_x0, adj_y1 - adj_y0, adj_v[0], adj_v[1], adj_v[2]);
    refresh(adj_x0, adj_y0, adj_x1, adj_y1);
}
static void adj_open(int kind) {                    // open the adjust dialog for brightness, blur, ...
    text_end(true);
    op_rect(&adj_x0, &adj_y0, &adj_x1, &adj_y1);
    if (!undo_snap(act, adj_x0, adj_y0, adj_x1 - adj_x0, adj_y1 - adj_y0, L[act].px, cw)) { say("Not enough memory for this effect", true); return; }
    adj_kind = kind; dlg = D_ADJ;
    for (int i = 0; i < 3; i++) adj_v[i] = adj_def[kind][i];
    adj_live = kind <= 3;                           // blurs are slow: they only preview when you let go of the slider
    if (kind == 2 || kind == 3) adj_preview();
}
static void adj_close(bool ok) {
    if (!ok) { Undo* e = &us[un - 1]; for (int j = 0; j < e->h; j++) copy_px(L[act].px + (e->y + j) * cw + e->x, e->buf + j * e->w, (unsigned)e->w); refresh(adj_x0, adj_y0, adj_x1, adj_y1); undo_free(e); un--; }
    else modified = true;
    dlg = D_NONE;
}
static void prompt_open(int kind, const char* init) { text_end(true); dlg = D_PROMPT; pkind = kind; scpy(pbuf, init, 40); plen = slen(pbuf); }   // kind 0 = rename layer, 1 = hex colour
static void prompt_done(bool ok) {
    dlg = D_NONE;
    if (!ok || !plen) return;
    if (pkind == 0) scpy(L[act].name, pbuf, 16);
    else {
        unsigned int v = 0; int n = 0;
        for (int i = 0; i < plen; i++) { char c = lowc(pbuf[i]); int d = (c >= '0' && c <= '9') ? c - '0' : ((c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1); if (d >= 0) { v = (v << 4) | (unsigned)d; n++; } }
        if (n == 6) set_color(v); else if (n == 3) set_color(((v >> 8 & 15) * 17 << 16) | ((v >> 4 & 15) * 17 << 8) | ((v & 15) * 17)); else say("Type 6 hex digits, like FF8800", true);
    }
}

// ---------------------------------------------------------------- UI: actions, hit areas, menus
enum { A_NONE, A_TOOL, A_MENU, A_NEW, A_OPEN, A_SAVE, A_SAVEPNG, A_SAVEXLP, A_UNDO, A_REDO, A_SELALL, A_DESEL, A_CLEAR, A_FILLSEL, A_SWAP,
       A_CROP, A_ROTCW, A_ROTCCW, A_FLIPH, A_FLIPV, A_ADJ, A_FX, A_ZIN, A_ZOUT, A_FIT, A_Z100, A_LADD, A_LDEL, A_LDUP, A_LUP, A_LDOWN, A_LREN,
       A_LMERGE, A_LBLEND, A_LSEL, A_LEYE, A_SWATCH, A_HEX, A_TARGET, A_SHAPE, A_TSCALE, A_ZMODE, A_SLIDER, A_OK, A_CANCEL, A_PRESET, A_BGMODE,
       A_ENTRY, A_SCROLL, A_FMT };
struct Hit { short x, y, w, h, act, sc; int arg; int* pv; int mn, mx; };   // a clickable rectangle registered while drawing
static Hit hits[200];
static int nh = 0, floor_modal = 0, floor_menu = 0;
static int CX = 0, CY = 0;                          // screen position of the client area (set at the start of every draw)
static int menu_open = -1;
static void addhit(int x, int y, int w, int h, int act, int arg) {
    if (nh >= 200) return;
    Hit* t = &hits[nh++]; t->x = (short)x; t->y = (short)y; t->w = (short)w; t->h = (short)h; t->act = (short)act; t->arg = arg; t->pv = 0; t->sc = 0; t->mn = t->mx = 0;
}
struct MI { const char* t; short act, arg; };
static const MI m_file[] = { { "New...", A_NEW, 0 }, { "Open...", A_OPEN, 0 }, { "Save", A_SAVE, 0 }, { "Save as PNG...", A_SAVEPNG, 0 }, { "Save as XLP (layers)...", A_SAVEXLP, 0 } };
static const MI m_edit[] = { { "Undo", A_UNDO, 0 }, { "Redo", A_REDO, 0 }, { "-", 0, 0 }, { "Select all", A_SELALL, 0 }, { "Deselect", A_DESEL, 0 }, { "Clear selection", A_CLEAR, 0 },
                             { "Fill with foreground", A_FILLSEL, 0 }, { "Swap colours", A_SWAP, 0 } };
static const MI m_image[] = { { "Crop to selection", A_CROP, 0 }, { "Rotate 90 clockwise", A_ROTCW, 0 }, { "Rotate 90 counter-clockwise", A_ROTCCW, 0 },
                              { "Flip layer horizontally", A_FLIPH, 0 }, { "Flip layer vertically", A_FLIPV, 0 }, { "-", 0, 0 },
                              { "Zoom in", A_ZIN, 0 }, { "Zoom out", A_ZOUT, 0 }, { "Fit on screen", A_FIT, 0 }, { "Actual size (100%)", A_Z100, 0 } };
static const MI m_adjust[] = { { "Brightness / Contrast...", A_ADJ, 0 }, { "Hue / Saturation...", A_ADJ, 1 }, { "Invert", A_FX, FX_INVERT }, { "Grayscale", A_FX, FX_GRAY },
                               { "Sepia", A_FX, FX_SEPIA }, { "Threshold...", A_ADJ, 2 }, { "Posterize...", A_ADJ, 3 } };
static const MI m_filter[] = { { "Box blur...", A_ADJ, 4 }, { "Gaussian blur...", A_ADJ, 5 }, { "Sharpen", A_FX, FX_SHARPEN }, { "Edge detect", A_FX, FX_EDGE }, { "Emboss", A_FX, FX_EMBOSS } };
static const MI* const menus[5] = { m_file, m_edit, m_image, m_adjust, m_filter };
static const int menu_n[5] = { 5, 8, 10, 7, 5 };
static const char* const menu_title[5] = { "File", "Edit", "Image", "Adjust", "Filter" };
static const int menu_x[5] = { 6, 54, 102, 160, 224 };

// ---------------------------------------------------------------- UI: small drawing helpers
static void ln(int x0, int y0, int x1, int y1, unsigned int c) {    // 1px line in screen coordinates
    int dx = iabs(x1 - x0), dy = -iabs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (int n = 0; n < 2000; n++) {
        gfx_pixel(x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}
static void circle(int cx, int cy, int r, unsigned int c) {          // 1px circle outline in screen coordinates
    int x = r, y = 0, e = 1 - r;
    while (x >= y) {
        gfx_pixel(cx + x, cy + y, c); gfx_pixel(cx - x, cy + y, c); gfx_pixel(cx + x, cy - y, c); gfx_pixel(cx - x, cy - y, c);
        gfx_pixel(cx + y, cy + x, c); gfx_pixel(cx - y, cy + x, c); gfx_pixel(cx + y, cy - x, c); gfx_pixel(cx - y, cy - x, c);
        y++; if (e < 0) e += 2 * y + 1; else { x--; e += 2 * (y - x) + 1; }
    }
}
static void dashes(int x0, int y0, int x1, int y1) {                 // dotted black/white rectangle outline (selection), screen coordinates [x0,x1) x [y0,y1)
    for (int x = x0; x < x1; ) { int e = (x | 3) + 1; if (e > x1) e = x1; unsigned c = ((x >> 2) & 1) ? 0xFFFFFF : 0x000000; gfx_hline(x, y0, e - x, c); gfx_hline(x, y1 - 1, e - x, c); x = e; }       // (in runs of 4: far fewer draw commands than one per pixel)
    for (int y = y0; y < y1; ) { int e = (y | 3) + 1; if (e > y1) e = y1; unsigned c = ((y >> 2) & 1) ? 0xFFFFFF : 0x000000; gfx_vline(x0, y, e - y, c); gfx_vline(x1 - 1, y, e - y, c); y = e; }
}
static void label(int x, int y, const char* s, unsigned int c = 0x14202E) { gfx_text(CX + x, CY + y, s, c, -1); }   // text at client position
// Glass push button. st: 0 normal, 1 pressed/selected, 2 disabled (no click).
static void ui_btn(int x, int y, int w, int h, const char* t, int act, int arg, int st) {
    unsigned int c0 = st == 1 ? 0xD4E6FA : 0xFDFEFF, c1 = st == 1 ? 0x9CC2EE : 0xDCE6F2, bd = st == 1 ? 0x3C6FA8 : 0x8CA2BD;
    gfx_gradient_v(CX + x, CY + y, w, h, c0, c1); gfx_rect(CX + x, CY + y, w, h, bd);
    if (st == 1) gfx_hline(CX + x + 1, CY + y + 1, w - 2, 0xE8F2FF);
    gfx_text(CX + x + (w - gfx_text_width(t)) / 2, CY + y + (h - 16) / 2, t, st == 2 ? 0x8E9BAD : 0x14202E, -1);
    if (st != 2) addhit(x, y, w, h, act, arg);
}
// Horizontal slider bound to *pv (range mn..mx). sc is a code the "value changed" handler uses.
static void ui_slider(int x, int y, int w, int* pv, int mn, int mx, int sc) {
    int v = clampi(*pv, mn, mx), kx = x + (v - mn) * (w - 10) / imax(1, mx - mn);
    gfx_fill(CX + x, CY + y + 6, w, 4, 0xA8B8CC); gfx_rect(CX + x, CY + y + 5, w, 6, 0x7F93AD);
    gfx_fill(CX + x + 1, CY + y + 7, kx - x + 4, 2, 0x4A8FD8);
    gfx_gradient_v(CX + kx, CY + y + 1, 10, 14, 0xFFFFFF, 0xC4D4EA); gfx_rect(CX + kx, CY + y + 1, 10, 14, 0x5A7494);
    if (nh < 200) { addhit(x, y, w, 16, A_SLIDER, 0); hits[nh - 1].pv = pv; hits[nh - 1].mn = mn; hits[nh - 1].mx = mx; hits[nh - 1].sc = (short)sc; }
}
static void tool_icon(int t, int x, int y, unsigned int c) {         // little pictures for the toolbox, 20x20, drawn from lines
    int X = CX + x, Y = CY + y;
    switch (t) {
    case T_BRUSH: ln(X + 15, Y + 3, X + 8, Y + 10, c); ln(X + 16, Y + 4, X + 9, Y + 11, c); gfx_fill(X + 3, Y + 10, 6, 6, 0x2E6DB4); gfx_rect(X + 3, Y + 10, 6, 6, c); break;
    case T_PENCIL: ln(X + 15, Y + 2, X + 5, Y + 12, c); ln(X + 17, Y + 4, X + 7, Y + 14, c); ln(X + 5, Y + 12, X + 4, Y + 16, c); ln(X + 7, Y + 14, X + 4, Y + 16, c); ln(X + 15, Y + 2, X + 17, Y + 4, c); break;
    case T_ERASER: ln(X + 3, Y + 12, X + 10, Y + 5, c); ln(X + 10, Y + 5, X + 17, Y + 12, c); ln(X + 17, Y + 12, X + 10, Y + 18, c); ln(X + 10, Y + 18, X + 3, Y + 12, c); ln(X + 6, Y + 15, X + 13, Y + 8, c); break;
    case T_FILL: ln(X + 3, Y + 9, X + 9, Y + 3, c); ln(X + 9, Y + 3, X + 15, Y + 9, c); ln(X + 15, Y + 9, X + 9, Y + 15, c); ln(X + 9, Y + 15, X + 3, Y + 9, c); gfx_fill(X + 16, Y + 12, 3, 5, 0x2E6DB4); break;
    case T_PICK: ln(X + 15, Y + 3, X + 7, Y + 11, c); ln(X + 16, Y + 4, X + 8, Y + 12, c); ln(X + 7, Y + 11, X + 4, Y + 16, c); ln(X + 8, Y + 12, X + 4, Y + 16, c); gfx_fill(X + 14, Y + 2, 4, 4, c); break;
    case T_LINE: ln(X + 3, Y + 16, X + 16, Y + 3, c); ln(X + 4, Y + 16, X + 17, Y + 3, c); break;
    case T_RECT: gfx_rect(X + 3, Y + 4, 14, 12, c); gfx_rect(X + 4, Y + 5, 12, 10, c); break;
    case T_ELLIPSE: circle(X + 10, Y + 10, 7, c); circle(X + 10, Y + 10, 6, c); break;
    case T_TEXT: gfx_text_bold(X + 6, Y + 2, "T", c, -1); break;
    case T_SELECT: dashes(X + 3, Y + 4, X + 17, Y + 16); gfx_pixel(X + 3, Y + 4, c); break;
    case T_MOVE: ln(X + 10, Y + 2, X + 10, Y + 18, c); ln(X + 2, Y + 10, X + 18, Y + 10, c); ln(X + 10, Y + 2, X + 7, Y + 5, c); ln(X + 10, Y + 2, X + 13, Y + 5, c); ln(X + 10, Y + 18, X + 7, Y + 15, c); ln(X + 10, Y + 18, X + 13, Y + 15, c); ln(X + 2, Y + 10, X + 5, Y + 7, c); ln(X + 2, Y + 10, X + 5, Y + 13, c); ln(X + 18, Y + 10, X + 15, Y + 7, c); ln(X + 18, Y + 10, X + 15, Y + 13, c); break;
    case T_CROP: ln(X + 6, Y + 2, X + 6, Y + 14, c); ln(X + 6, Y + 14, X + 18, Y + 14, c); ln(X + 2, Y + 6, X + 14, Y + 6, c); ln(X + 14, Y + 6, X + 14, Y + 18, c); break;
    case T_ZOOM: circle(X + 8, Y + 8, 5, c); circle(X + 8, Y + 8, 4, c); ln(X + 12, Y + 12, X + 17, Y + 17, c); ln(X + 13, Y + 12, X + 17, Y + 16, c); break;
    default: gfx_rect(X + 5, Y + 8, 10, 9, c); for (int i = 0; i < 4; i++) gfx_vline(X + 6 + i * 3, Y + 3 + (i == 0 ? 2 : (i == 3 ? 3 : 0)), 6, c); ln(X + 5, Y + 12, X + 2, Y + 9, c); break;
    }
}
// Glass bar background (vertical gradient + bottom line)
static void glass(int x, int y, int w, int h, unsigned int c0, unsigned int c1) { gfx_gradient_v(CX + x, CY + y, w, h, c0, c1); }
// "Label [slider] value" in the options bar; returns the x where the next control may start.
static int opt_slider(int x, const char* name, int* pv, int mn, int mx, int w, int sc, const char* unit) {
    label(x, OPT_Y + 7, name); x += gfx_text_width(name) + 6;
    ui_slider(x, OPT_Y + 7, w, pv, mn, mx, sc); x += w + 6;
    char t[16]; int n = num(t, *pv); for (const char* u = unit; *u; u++) t[n++] = *u; t[n] = 0;
    label(x, OPT_Y + 7, t, 0x1F4F8A);
    return x + 40 + 12;
}

// ---------------------------------------------------------------- UI: drawing the window
static int hov_x = -1, hov_y = -1;                  // mouse position in canvas pixels (-1 = not over the canvas)
static int hov_vx = -1000, hov_vy = -1000;          // mouse position in client pixels (for the brush circle)
static const unsigned int swatch[24] = {
    0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xC0C0C0, 0x808080, 0xFF0000, 0x00FF00, 0xFFFF00,
    0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF, 0xFF8000, 0x804000, 0xFF80C0, 0xFFFF80, 0x80FF80, 0x80C0FF, 0x404040, 0xE0E0E0 };
static void hsv_image_build() {                     // the saturation/value square for the current hue
    if (!hsvimg) return;
    for (int j = 0; j < HSV_N; j++) for (int i = 0; i < HSV_N; i++) hsvimg[j * HSV_N + i] = hsv_rgb(hue, i * 255 / (HSV_N - 1), 255 - j * 255 / (HSV_N - 1));
    hsv_dirty = false;
}
static void draw_toolbox() {                        // left strip: 14 tools in two columns, then the two colours
    glass(0, MENU_H + OPT_H, TOOL_W, PH - MENU_H - OPT_H - 22, 0xEEF3FA, 0xD2DFEF);
    gfx_vline(CX + TOOL_W - 1, CY + MENU_H + OPT_H, PH - MENU_H - OPT_H - 22, 0xA9BBD2);
    for (int t = 0; t < T_COUNT; t++) {
        int x = 2 + (t & 1) * 25, y = 64 + (t >> 1) * 26;
        ui_btn(x, y, 24, 24, "", A_TOOL, t, tool == t ? 1 : 0);
        tool_icon(t, x + 2, y + 2, 0x1A2A3E);
    }
    // foreground / background colour boxes (click one to choose which the picker edits)
    int bx = 18, by = 256;
    gfx_fill(CX + bx + 8, CY + by + 8, 22, 22, 0x000000); gfx_fill(CX + bx + 9, CY + by + 9, 20, 20, 0xFFFFFF);
    gfx_fill(CX + bx + 10, CY + by + 10, 18, 18, bg); addhit(bx + 8, by + 8, 22, 22, A_TARGET, 1);
    if (edit_bg) gfx_rect(CX + bx + 8, CY + by + 8, 22, 22, 0x2E7DE0);
    gfx_fill(CX + bx - 6, CY + by - 6, 22, 22, 0x000000); gfx_fill(CX + bx - 5, CY + by - 5, 20, 20, 0xFFFFFF);
    gfx_fill(CX + bx - 4, CY + by - 4, 18, 18, fg); addhit(bx - 6, by - 6, 22, 22, A_TARGET, 0);
    if (!edit_bg) gfx_rect(CX + bx - 6, CY + by - 6, 22, 22, 0x2E7DE0);
    ui_btn(4, 300, 44, 20, "Swap", A_SWAP, 0, 0);
    ui_btn(4, 326, 20, 20, "-", A_ZOUT, 0, 0); ui_btn(28, 326, 20, 20, "+", A_ZIN, 0, 0);
    ui_btn(4, 350, 44, 20, "Fit", A_FIT, 0, 0); ui_btn(4, 374, 44, 20, "1:1", A_Z100, 0, 0);
    ui_btn(4, 402, 44, 20, "Undo", A_UNDO, 0, un ? 0 : 2); ui_btn(4, 426, 44, 20, "Redo", A_REDO, 0, rn ? 0 : 2);
}
static void draw_menubar() {                        // File Edit Image Adjust Filter + quick info
    glass(0, 0, PW, MENU_H, 0xF8FBFE, 0xD6E3F3); gfx_hline(CX, CY + MENU_H - 1, PW, 0x9FB3CC);
    for (int m = 0; m < 5; m++) {
        int w = gfx_text_width(menu_title[m]) + 14;
        if (menu_open == m) { gfx_gradient_v(CX + menu_x[m] - 2, CY + 3, w, 22, 0xD4E6FA, 0x9CC2EE); gfx_rect(CX + menu_x[m] - 2, CY + 3, w, 22, 0x3C6FA8); }
        label(menu_x[m] + 5, 6, menu_title[m]);
        addhit(menu_x[m] - 2, 3, w, 22, A_MENU, m);
    }
    char t[80]; int n = 0;
    const char* nm = docpath[0] ? docpath : "Untitled";
    int l = slen(nm); if (l > 36) nm += l - 36;
    for (int i = 0; nm[i]; i++) t[n++] = nm[i];
    if (modified) t[n++] = '*';
    t[n] = 0;
    label(PW - 8 - gfx_text_width(t), 6, t, 0x35506F);
}
static void draw_options() {                        // the tool options bar
    glass(0, OPT_Y, PW, OPT_H, 0xE6EEF8, 0xCFDDEE); gfx_hline(CX, CY + OPT_Y + OPT_H - 1, PW, 0x9FB3CC);
    gfx_text_bold(CX + 8, CY + OPT_Y + 7, tool_name[tool], 0x1B3552, -1);
    int x = 128;
    switch (tool) {
    case T_BRUSH: case T_ERASER:
        x = opt_slider(x, "Size", &opt_size, 1, 100, 90, 1, "");
        x = opt_slider(x, "Hardness", &opt_hard, 0, 100, 90, 0, "%");
        opt_slider(x, "Opacity", &opt_opa, 1, 100, 90, 0, "%"); break;
    case T_PENCIL: case T_LINE:
        x = opt_slider(x, "Size", &opt_size, 1, 100, 110, 1, "");
        opt_slider(x, "Opacity", &opt_opa, 1, 100, 110, 0, "%"); break;
    case T_FILL:
        x = opt_slider(x, "Tolerance", &opt_tol, 0, 100, 120, 0, "%");
        opt_slider(x, "Opacity", &opt_opa, 1, 100, 110, 0, "%"); break;
    case T_RECT: case T_ELLIPSE: {
        static const char* const sm[3] = { "Outline", "Filled", "Both" };
        for (int i = 0; i < 3; i++) ui_btn(x + i * 62, OPT_Y + 3, 60, 22, sm[i], A_SHAPE, i, opt_shape == i ? 1 : 0);
        x += 196;
        x = opt_slider(x, "Size", &opt_size, 1, 40, 80, 1, "");
        opt_slider(x, "Opacity", &opt_opa, 1, 100, 80, 0, "%"); break; }
    case T_TEXT: {
        label(x, OPT_Y + 7, "Scale");
        static const char* const ts[4] = { "1x", "2x", "3x", "4x" };
        for (int i = 0; i < 4; i++) ui_btn(x + 48 + i * 36, OPT_Y + 3, 34, 22, ts[i], A_TSCALE, i + 1, opt_tscale == i + 1 ? 1 : 0);
        opt_slider(x + 210, "Opacity", &opt_opa, 1, 100, 110, 0, "%"); break; }
    case T_ZOOM:
        ui_btn(x, OPT_Y + 3, 70, 22, "Zoom in", A_ZMODE, 0, opt_zout ? 0 : 1); ui_btn(x + 76, OPT_Y + 3, 78, 22, "Zoom out", A_ZMODE, 1, opt_zout ? 1 : 0); break;
    default: label(x, OPT_Y + 7, tool_hint[tool], 0x4A6580); break;
    }
}
static void draw_colors() {                         // right panel, top: HSV square, hue bar, hex box, swatches
    int px = PAN_X + 8;
    if (hsv_dirty) hsv_image_build();
    if (hsvimg) gfx_blit_scaled(CX + px, CY + 36, HSV_N, HSV_N, hsvimg, HSV_N, HSV_N, HSV_N);
    gfx_rect(CX + px - 1, CY + 35, HSV_N + 2, HSV_N + 2, 0x6F849F);
    int mx = px + sat * (HSV_N - 1) / 255, my = 36 + (255 - val) * (HSV_N - 1) / 255;
    circle(CX + mx, CY + my, 4, 0xFFFFFF); circle(CX + mx, CY + my, 5, 0x000000);
    int hx = px + HSV_N + 8;
    for (int j = 0; j < HSV_N; j++) gfx_fill(CX + hx, CY + 36 + j, 16, 1, hsv_rgb(j * 359 / (HSV_N - 1), 255, 255));
    gfx_rect(CX + hx - 1, CY + 35, 18, HSV_N + 2, 0x6F849F);
    int hy = 36 + hue * (HSV_N - 1) / 359;
    gfx_rect(CX + hx - 3, CY + hy - 2, 22, 5, 0x000000); gfx_rect(CX + hx - 2, CY + hy - 1, 20, 3, 0xFFFFFF);
    addhit(px, 36, HSV_N, HSV_N, A_SLIDER, 0); hits[nh - 1].sc = 101;
    addhit(hx, 36, 16, HSV_N, A_SLIDER, 0); hits[nh - 1].sc = 102;
    // current colour + hex
    unsigned int cur = edit_bg ? bg : fg;
    gfx_fill(CX + hx + 22, CY + 36, 34, 34, 0x6F849F); gfx_fill(CX + hx + 23, CY + 37, 32, 32, cur);
    static const char hexd[] = "0123456789ABCDEF";
    char t[10] = "#RRGGBB";
    for (int i = 0; i < 6; i++) t[1 + i] = hexd[(cur >> (20 - 4 * i)) & 15];
    gfx_fill(CX + px, CY + 160, 74, 20, 0xFFFFFF); gfx_rect(CX + px, CY + 160, 74, 20, 0x7F93AD);
    label(px + 5, 162, t, 0x14202E); addhit(px, 160, 74, 20, A_HEX, 0);
    label(px + 82, 162, edit_bg ? "Editing back colour" : "Editing front colour", 0x4A6580);
    // swatches
    for (int i = 0; i < 24; i++) {
        int x = px + (i % 12) * 15 + 0, y = 186 + (i / 12) * 17;
        gfx_fill(CX + x, CY + y, 14, 14, swatch[i]); gfx_rect(CX + x, CY + y, 14, 14, 0x6F849F); addhit(x, y, 14, 14, A_SWATCH, i);
    }
}
static void draw_layers() {                         // right panel, bottom: the layer list and its buttons
    int px = PAN_X + 8;
    gfx_text_bold(CX + px, CY + 222, "Layers", 0x1B3552, -1);
    for (int k = 0; k < nl; k++) {
        int i = nl - 1 - k, y = 242 + k * 24;
        bool on = i == act;
        gfx_gradient_v(CX + px, CY + y, 184, 23, on ? 0xD4E6FA : 0xF6F9FD, on ? 0x9CC2EE : 0xE2EBF6);
        gfx_rect(CX + px, CY + y, 184, 23, on ? 0x3C6FA8 : 0xA9BBD2);
        addhit(px, y, 184, 23, A_LSEL, i);
        // eye box
        gfx_fill(CX + px + 3, CY + y + 4, 14, 14, 0xFFFFFF); gfx_rect(CX + px + 3, CY + y + 4, 14, 14, 0x6F849F);
        if (L[i].vis) { ln(CX + px + 5, CY + y + 12, CX + px + 8, CY + y + 16, 0x1A8A2A); ln(CX + px + 8, CY + y + 16, CX + px + 14, CY + y + 8, 0x1A8A2A); ln(CX + px + 5, CY + y + 11, CX + px + 8, CY + y + 15, 0x1A8A2A); ln(CX + px + 8, CY + y + 15, CX + px + 14, CY + y + 7, 0x1A8A2A); }
        addhit(px + 3, y + 4, 14, 14, A_LEYE, i);
        // thumbnail
        static unsigned int thumb[28 * 20];                // the little picture is built first and drawn in one piece
        for (int ty = 0; ty < 20; ty++) for (int tx = 0; tx < 28; tx++) {
            unsigned int c = L[i].px[(ty * ch / 20) * cw + (tx * cw / 28)], a = c >> 24;
            unsigned int chk = (((tx >> 2) + (ty >> 2)) & 1) ? 0xB4B4B4 : 0xEAEAEA;
            unsigned int o = a == 255 ? (c & 0xFFFFFF) : (a == 0 ? chk : gfx_mix(chk, c & 0xFFFFFF, (int)(a * 256 / 255)));
            thumb[ty * 28 + tx] = o;
        }
        gfx_blit_scaled(CX + px + 22, CY + y + 2, 28, 20, thumb, 28, 20, 28);
        gfx_rect(CX + px + 21, CY + y + 1, 30, 22, 0x6F849F);
        char nm[17]; scpy(nm, L[i].name, 13);
        label(px + 56, y + 4, nm, L[i].vis ? 0x14202E : 0x7C8A9C);
    }
    ui_btn(px, 436, 44, 22, "Add", A_LADD, 0, nl < MAXL ? 0 : 2); ui_btn(px + 46, 436, 44, 22, "Del", A_LDEL, 0, nl > 1 ? 0 : 2);
    ui_btn(px + 92, 436, 44, 22, "Dup", A_LDUP, 0, nl < MAXL ? 0 : 2); ui_btn(px + 138, 436, 46, 22, "Name", A_LREN, 0, 0);
    ui_btn(px, 462, 60, 22, "Up", A_LUP, 0, act < nl - 1 ? 0 : 2); ui_btn(px + 62, 462, 60, 22, "Down", A_LDOWN, 0, act > 0 ? 0 : 2); ui_btn(px + 124, 462, 60, 22, "Merge", A_LMERGE, 0, act > 0 ? 0 : 2);
    char t[32]; scpy(t, "Blend: ", 32); scpy(t + 7, blend_name[L[act].blend], 20);
    ui_btn(px, 488, 184, 22, t, A_LBLEND, 0, 0);
    char o[24]; scpy(o, "Opacity ", 24); int n = 8; n += num(o + n, L[act].opa); o[n++] = '%'; o[n] = 0;
    label(px, 516, o);
    ui_slider(px, 536, 184, &L[act].opa, 0, 100, 2);
}
// The dark picture area: the prebuilt view + the overlays (canvas border, selection, brush circle, text caret).
static void draw_canvas() {
    int x = CX + VX, y = CY + VY;
    gfx_blit_scaled(x, y, VW, VH, view, VW, VH, VW);
    gfx_clip(x, y, VW, VH);
    gfx_rect(x + vox - 1, y + voy - 1, cvw() + 2, cvh() + 2, 0x0C0D0F);
    if (sel_on) dashes(x + vox + sx0 * zoom / 100, y + voy + sy0 * zoom / 100, x + vox + sx1 * zoom / 100 + 1, y + voy + sy1 * zoom / 100 + 1);
    if (txt_on) {
        int col = 0, row = 0; for (int i = 0; i < txt_len; i++) { if (txt[i] == 10) { col = 0; row++; } else col++; }
        int cx = x + vox + (txt_x + col * 8 * opt_tscale) * zoom / 100, cy = y + voy + (txt_y + row * 16 * opt_tscale) * zoom / 100;
        gfx_fill(cx, cy, 2, imax(8, 16 * opt_tscale * zoom / 100), 0xFFFFFF); gfx_vline(cx + 2, cy, imax(8, 16 * opt_tscale * zoom / 100), 0x000000);
    }
    if (hov_vx >= VX && hov_vx < VX + VW && hov_vy >= VY && hov_vy < VY + VH && dlg == D_NONE && menu_open < 0) {
        int mx = CX + hov_vx, my = CY + hov_vy;
        if (tool == T_BRUSH || tool == T_PENCIL || tool == T_ERASER) {
            int r = opt_size * zoom / 200; if (r < 2) r = 2;
            circle(mx, my, r + 1, 0x000000); circle(mx, my, r, 0xFFFFFF);
        } else if (tool != T_HAND && tool != T_ZOOM) { gfx_hline(mx - 6, my, 13, 0xFFFFFF); gfx_vline(mx, my - 6, 13, 0xFFFFFF); gfx_hline(mx - 5, my + 1, 11, 0x000000); gfx_vline(mx + 1, my - 5, 11, 0x000000); }
    }
    gfx_noclip();
}
static void draw_status() {                         // bottom bar: message/hint, mouse position, size and zoom
    glass(0, ST_Y, PW, PH - ST_Y, 0xEEF3FA, 0xD2DFEF); gfx_hline(CX, CY + ST_Y, PW, 0x9FB3CC);
    label(8, ST_Y + 3, msg[0] ? msg : tool_hint[tool], msg_err ? 0xB02020 : 0x203040);
    char t[48]; int n = 0;
    if (hov_x >= 0 && hov_y >= 0 && hov_x < cw && hov_y < ch) {
        n += num(t, hov_x); t[n++] = ','; t[n++] = ' '; n += num(t + n, hov_y); t[n++] = ' '; t[n++] = ' ';
        unsigned int c = comp[hov_y * cw + hov_x];
        static const char hexd[] = "0123456789ABCDEF"; t[n++] = '#';
        for (int i = 0; i < 6; i++) t[n++] = hexd[(c >> (20 - 4 * i)) & 15];
        t[n] = 0;
        label(500, ST_Y + 3, t, 0x35506F);
    }
    n = 0; n += num(t, cw); t[n++] = 'x'; n += num(t + n, ch); t[n++] = ' '; t[n++] = ' '; n += num(t + n, zoom); t[n++] = '%'; t[n] = 0;
    label(PW - 8 - gfx_text_width(t), ST_Y + 3, t, 0x35506F);
}

// ---------------------------------------------------------------- UI: menus and dialogs (drawing)
static void draw_menu() {                           // the open drop-down menu
    int m = menu_open;
    int wmax = 0; for (int i = 0; i < menu_n[m]; i++) wmax = imax(wmax, gfx_text_width(menus[m][i].t));
    int w = wmax + 36, h = 6, x = menu_x[m] - 2, y = MENU_H - 2;
    for (int i = 0; i < menu_n[m]; i++) h += menus[m][i].t[0] == '-' && !menus[m][i].t[1] ? 8 : 22;
    gfx_blend(CX + x + 3, CY + y + 3, w, h, 0x000000, 70);
    gfx_fill(CX + x, CY + y, w, h, 0xF6F9FD); gfx_rect(CX + x, CY + y, w, h, 0x7F93AD);
    floor_menu = nh;
    int yy = y + 3;
    for (int i = 0; i < menu_n[m]; i++) {
        const MI* it = &menus[m][i];
        if (it->t[0] == '-' && !it->t[1]) { gfx_hline(CX + x + 6, CY + yy + 3, w - 12, 0xC2CFE0); yy += 8; continue; }
        bool dis = (it->act == A_UNDO && !un) || (it->act == A_REDO && !rn);
        bool hov = !dis && hov_vx >= x && hov_vx < x + w && hov_vy >= yy && hov_vy < yy + 22;
        if (hov) { gfx_gradient_v(CX + x + 2, CY + yy, w - 4, 22, 0xD4E6FA, 0xA8CBF0); gfx_rect(CX + x + 2, CY + yy, w - 4, 22, 0x6F9FD4); }
        label(x + 14, yy + 3, it->t, dis ? 0x8E9BAD : 0x14202E);
        if (!dis) { addhit(x + 2, yy, w - 4, 22, it->act, it->arg); }
        yy += 22;
    }
}
static void dlg_frame(int x, int y, int w, int h, const char* title) {   // dimmed background + a glass dialog box with a title bar
    gfx_blend(CX, CY, PW, PH, 0x000000, 110);
    gfx_blend(CX + x + 5, CY + y + 6, w, h, 0x000000, 90);
    gfx_fill(CX + x, CY + y, w, h, 0xF2F6FB); gfx_rect(CX + x, CY + y, w, h, 0x4F6A8C); gfx_rect(CX + x + 1, CY + y + 1, w - 2, h - 2, 0xFFFFFF);
    gfx_gradient_v(CX + x + 2, CY + y + 2, w - 4, 26, 0xD3E4F8, 0x9DBFEA); gfx_hline(CX + x + 2, CY + y + 28, w - 4, 0x6F9FD4);
    gfx_text_bold(CX + x + 12, CY + y + 6, title, 0x14304F, -1);
}
static void draw_dialog() {
    floor_modal = nh;
    if (dlg == D_NEW) {
        int x = 240, y = 150, w = 420, h = 300;
        dlg_frame(x, y, w, h, "New picture");
        label(x + 16, y + 38, "Size");
        for (int i = 0; i < 8; i++) {
            char t[24]; int n = num(t, presets[i][0]); t[n++] = ' '; t[n++] = 'x'; t[n++] = ' '; n += num(t + n, presets[i][1]); t[n] = 0;
            ui_btn(x + 16 + (i & 1) * 198, y + 58 + (i >> 1) * 30, 190, 26, t, A_PRESET, i, nw_preset == i ? 1 : 0);
        }
        label(x + 16, y + 186, "Background");
        static const char* const bgn[3] = { "White", "Transparent", "Back colour" };
        for (int i = 0; i < 3; i++) ui_btn(x + 16 + i * 130, y + 208, 124, 26, bgn[i], A_BGMODE, i, nw_bg == i ? 1 : 0);
        ui_btn(x + w - 190, y + h - 40, 84, 28, "Create", A_OK, 0, 0); ui_btn(x + w - 98, y + h - 40, 84, 28, "Cancel", A_CANCEL, 0, 0);
    } else if (dlg == D_ADJ) {
        int ns = 0; while (ns < 3 && adj_lab[adj_kind][ns]) ns++;
        int x = 230, y = 170, w = 440, h = 112 + ns * 34;
        dlg_frame(x, y, w, h, adj_title[adj_kind]);
        for (int i = 0; i < ns; i++) {
            label(x + 18, y + 46 + i * 34, adj_lab[adj_kind][i]);
            ui_slider(x + 130, y + 46 + i * 34, 220, &adj_v[i], adj_min[adj_kind][i], adj_max[adj_kind][i], 10 + i);
            char t[12]; num(t, adj_v[i]); label(x + 362, y + 46 + i * 34, t, 0x1F4F8A);
        }
        label(x + 18, y + 54 + ns * 34, adj_live ? "The picture updates while you drag." : "Let go of the slider to see the result.", 0x4A6580);
        label(x + 18, y + 72 + ns * 34, sel_on ? "Works on the selection." : "Works on the active layer.", 0x4A6580);
        ui_btn(x + w - 190, y + h - 40, 84, 28, "OK", A_OK, 0, 0); ui_btn(x + w - 98, y + h - 40, 84, 28, "Cancel", A_CANCEL, 0, 0);
    } else if (dlg == D_PROMPT) {
        int x = 270, y = 220, w = 360, h = 140;
        dlg_frame(x, y, w, h, pkind == 0 ? "Rename layer" : "Hex colour (RRGGBB)");
        gfx_fill(CX + x + 18, CY + y + 46, w - 36, 26, 0xFFFFFF); gfx_rect(CX + x + 18, CY + y + 46, w - 36, 26, 0x6F849F);
        label(x + 24, y + 51, pbuf); gfx_fill(CX + x + 24 + plen * 8, CY + y + 51, 2, 16, 0x14202E);
        ui_btn(x + w - 190, y + h - 40, 84, 28, "OK", A_OK, 0, 0); ui_btn(x + w - 98, y + h - 40, 84, 28, "Cancel", A_CANCEL, 0, 0);
    } else if (dlg == D_OPEN || dlg == D_SAVE) {
        int x = 170, y = 100, w = 560, h = 400;
        dlg_frame(x, y, w, h, dlg == D_OPEN ? "Open picture" : "Save picture as");
        char path[128]; build_path(path, ""); if (slen(path) > 1) path[slen(path) - 1] = 0;
        label(x + 14, y + 36, "Folder:"); label(x + 70, y + 36, path, 0x1F4F8A);
        gfx_fill(CX + x + 14, CY + y + 58, 500, FROWS * 20 + 2, 0xFFFFFF); gfx_rect(CX + x + 14, CY + y + 58, 500, FROWS * 20 + 2, 0x6F849F);
        for (int r = 0; r < FROWS; r++) {
            int v = fscroll + r; if (v >= fcnt) break;
            int ry = y + 59 + r * 20, idx = fidx[v];
            if (v == fsel) gfx_fill(CX + x + 15, CY + ry, 498, 20, 0xBBD8F6);
            bool dir = idx < 0 || (fe[idx].attr & FAT_DIR);
            if (dir) { gfx_fill(CX + x + 20, CY + ry + 6, 14, 9, 0xE8B83A); gfx_rect(CX + x + 20, CY + ry + 6, 14, 9, 0x8A6A10); }
            else { gfx_fill(CX + x + 22, CY + ry + 4, 10, 13, 0xF4F8FF); gfx_rect(CX + x + 22, CY + ry + 4, 10, 13, 0x5F7EA6); }
            char nm[48]; scpy(nm, idx < 0 ? ".. (up one folder)" : fe[idx].name, 48);
            label(x + 42, ry + 2, nm, dir ? 0x1F4F8A : 0x14202E);
            if (!dir) { char t[20]; int n = num(t, (int)((fe[idx].size + 1023) / 1024)); t[n++] = ' '; t[n++] = 'K'; t[n++] = 'B'; t[n] = 0; label(x + 500 - gfx_text_width(t) - 2, ry + 2, t, 0x55708F); }
            addhit(x + 15, ry, 498, 20, A_ENTRY, v);
        }
        ui_btn(x + 518, y + 58, 28, 26, "\x18", A_SCROLL, -1, 0); ui_btn(x + 518, y + 58 + FROWS * 20 - 24, 28, 26, "\x19", A_SCROLL, 1, 0);
        label(x + 14, y + 292, "File name:");
        gfx_fill(CX + x + 100, CY + y + 288, 300, 24, 0xFFFFFF); gfx_rect(CX + x + 100, CY + y + 288, 300, 24, 0x6F849F);
        int off = slen(fname) > 36 ? slen(fname) - 36 : 0;
        label(x + 106, y + 292, fname + off); gfx_fill(CX + x + 106 + (slen(fname) - off) * 8, CY + y + 292, 2, 16, 0x14202E);
        if (dlg == D_SAVE) { ui_btn(x + 410, y + 288, 60, 24, "PNG", A_FMT, 0, ffmt == 0 ? 1 : 0); ui_btn(x + 474, y + 288, 60, 24, "XLP", A_FMT, 1, ffmt == 1 ? 1 : 0); }
        label(x + 14, y + 322, dlg == D_SAVE ? (ffmt ? "XLP keeps all layers. PNG saves the flattened picture." : "PNG saves the flattened picture (transparency is kept).") : "Click a folder to enter it, a picture to select it.", 0x4A6580);
        if (msg[0] && msg_err) label(x + 14, y + 342, msg, 0xB02020);
        ui_btn(x + w - 190, y + h - 40, 84, 28, dlg == D_OPEN ? "Open" : "Save", A_OK, 0, 0); ui_btn(x + w - 98, y + h - 40, 84, 28, "Cancel", A_CANCEL, 0, 0);
    }
}
static void p_draw(GWin* w, int cx, int cy) {
    (void)w;
    CX = cx; CY = cy; nh = 0; floor_modal = 0; floor_menu = 0;
    if (!inited) { gfx_fill(cx, cy, PW, PH, 0xF4F8FD); return; }
    gfx_fill(cx, cy + VY, PAN_X, VH, BGVIEW);
    draw_canvas();
    glass(PAN_X, MENU_H, PW - PAN_X, ST_Y - MENU_H, 0xEEF3FA, 0xD2DFEF); gfx_vline(cx + PAN_X, cy + MENU_H, ST_Y - MENU_H, 0x9FB3CC);
    draw_colors(); draw_layers();
    draw_toolbox(); draw_menubar(); draw_options(); draw_status();
    if (menu_open >= 0 && dlg == D_NONE) draw_menu();
    if (dlg != D_NONE) draw_dialog();
}

// ---------------------------------------------------------------- input: actions
enum { DK_NONE, DK_SLIDER, DK_SV, DK_HUE, DK_CANVAS, DK_PAN };
static int drag = DK_NONE;
static int* d_pv = 0; static int d_mn, d_mx, d_x, d_w, d_sc;       // the slider being dragged
static int pan_ox, pan_oy;
static int fdiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }   // division that rounds down for negative numbers too
static void to_canvas(int x, int y, int* px, int* py) { *px = fdiv((x - VX - vox) * 100, zoom); *py = fdiv((y - VY - voy) * 100, zoom); }   // client pixel -> canvas pixel
static int pend_x0 = 1 << 20, pend_y0 = 1 << 20, pend_x1 = -1, pend_y1 = -1;   // screen area of the view that needs repainting
// Tells the window manager which part of the window to repaint (so a brush stroke does not redraw everything).
static void damage_client(int x, int y, int w, int h) { if (CX || CY) gwin_damage_rect(CX + x, CY + y, w, h); }
static void damage_canvas_rect(int x0, int y0, int x1, int y1) {    // canvas rectangle -> screen damage
    int a = VX + vox + x0 * zoom / 100 - 3, b = VY + voy + y0 * zoom / 100 - 3, c = VX + vox + (x1 * zoom + 99) / 100 + 3, d = VY + voy + (y1 * zoom + 99) / 100 + 3;
    a = imax(a, VX); b = imax(b, VY); c = imin(c, VX + VW); d = imin(d, VY + VH);
    if (c > a && d > b) damage_client(a, b, c - a, d - b);
}
static void hover_damage(int vx, int vy) {          // repaint the little square around the brush circle
    int r = imax(8, opt_size * zoom / 200 + 6);
    damage_client(vx - r, vy - r, 2 * r + 1, 2 * r + 1);
}
static void new_tool(int t) { if (t != tool) { text_end(true); tool = t; msg[0] = 0; } }
static void do_fx_action(int fx) { if (!L[act].vis) { say("The layer is hidden", true); return; } apply_fx(fx, 0, 0, 0); }
// Everything a button, menu item or key can do.
static void do_action(int a, int arg) {
    if (a != A_NONE && a != A_SLIDER) msg[0] = 0;
    switch (a) {
    case A_TOOL: new_tool(arg); break;
    case A_MENU: menu_open = menu_open == arg ? -1 : arg; return;
    case A_NEW: text_end(true); dlg = D_NEW; break;
    case A_OPEN: file_dialog_open(D_OPEN); break;
    case A_SAVE: do_save(); break;
    case A_SAVEPNG: ffmt = 0; file_dialog_open(D_SAVE); break;
    case A_SAVEXLP: ffmt = 1; file_dialog_open(D_SAVE); break;
    case A_UNDO: text_end(true); do_undo(); break;
    case A_REDO: text_end(true); do_redo(); break;
    case A_SELALL: text_end(true); sel_set(0, 0, cw, ch); break;
    case A_DESEL: sel_on = 0; break;
    case A_CLEAR: if (L[act].vis) sel_clear_pixels(); break;
    case A_FILLSEL: if (L[act].vis) sel_fill_fg(); break;
    case A_SWAP: { unsigned int t = fg; fg = bg; bg = t; rgb_hsv(edit_bg ? bg : fg); hsv_dirty = true; break; }
    case A_CROP: do_crop(); break;
    case A_ROTCW: do_rotate(true); break;
    case A_ROTCCW: do_rotate(false); break;
    case A_FLIPH: do_fx_action(FX_FLIPH); break;
    case A_FLIPV: do_fx_action(FX_FLIPV); break;
    case A_ADJ: if (L[act].vis) adj_open(arg); else say("The layer is hidden", true); break;
    case A_FX: do_fx_action(arg); break;
    case A_ZIN: zoom_step(1, cw / 2, ch / 2); break;
    case A_ZOUT: zoom_step(-1, cw / 2, ch / 2); break;
    case A_FIT: view_fit(); view_all(); break;
    case A_Z100: zoom = 100; view_center(); view_all(); break;
    case A_LADD: layer_add(); break;
    case A_LDEL: layer_del(); break;
    case A_LDUP: layer_dup(); break;
    case A_LUP: layer_move(1); break;
    case A_LDOWN: layer_move(-1); break;
    case A_LREN: prompt_open(0, L[act].name); break;
    case A_LMERGE: layer_merge_down(); break;
    case A_LBLEND: L[act].blend = (L[act].blend + 1) & 3; comp_update(0, 0, cw, ch); view_all(); break;
    case A_LSEL: text_end(true); act = arg; break;
    case A_LEYE: text_end(true); L[arg].vis = !L[arg].vis; comp_update(0, 0, cw, ch); view_all(); break;
    case A_SWATCH: set_color(swatch[arg]); hsv_dirty = true; break;
    case A_HEX: { static const char hexd[] = "0123456789ABCDEF"; char t[8]; unsigned c = edit_bg ? bg : fg; for (int i = 0; i < 6; i++) t[i] = hexd[(c >> (20 - 4 * i)) & 15]; t[6] = 0; prompt_open(1, t); break; }
    case A_TARGET: edit_bg = arg != 0; rgb_hsv(edit_bg ? bg : fg); hsv_dirty = true; break;
    case A_SHAPE: opt_shape = arg; break;
    case A_TSCALE: opt_tscale = arg; if (txt_on) text_redraw(); break;
    case A_ZMODE: opt_zout = arg; break;
    case A_PRESET: nw_preset = arg; break;
    case A_BGMODE: nw_bg = arg; break;
    case A_ENTRY: {
        int idx = fidx[arg];
        if (idx < 0) { if (fdep > 0) { fdep--; fl_load(); } }
        else if (fe[idx].attr & FAT_DIR) { if (fdep < 8) { fdir[fdep] = fe[idx].cluster; scpy(fdname[fdep], fe[idx].name, 64); fdep++; fl_load(); } }
        else { fsel = arg; scpy(fname, fe[idx].name, 48); }
        break; }
    case A_SCROLL: fscroll = clampi(fscroll + arg * 5, 0, imax(0, fcnt - FROWS)); break;
    case A_FMT: ffmt = arg; { int l = slen(fname); if (l > 4 && (has_ext(fname, ".png") || has_ext(fname, ".xlp"))) scpy(fname + l - 4, arg ? ".xlp" : ".png", 5); } break;
    case A_OK:
        if (dlg == D_NEW) { dlg = D_NONE; doc_new(presets[nw_preset][0], presets[nw_preset][1], nw_bg); }
        else if (dlg == D_ADJ) { if (!adj_live) adj_preview(); adj_close(true); }
        else if (dlg == D_PROMPT) prompt_done(true);
        else if (dlg == D_OPEN || dlg == D_SAVE) file_dialog_go();
        break;
    case A_CANCEL:
        if (dlg == D_ADJ) adj_close(false);
        else if (dlg == D_PROMPT) prompt_done(false);
        else if (dlg == D_OPEN || dlg == D_SAVE) file_dialog_close();
        else dlg = D_NONE;
        break;
    default: break;
    }
    menu_open = -1;
}
static void sv_set(int x, int y) {                  // mouse on the colour square
    sat = clampi((x - (PAN_X + 8)) * 255 / (HSV_N - 1), 0, 255); val = 255 - clampi((y - 36) * 255 / (HSV_N - 1), 0, 255); pick_apply();
}
static void hue_set(int y) { hue = clampi((y - 36) * 359 / (HSV_N - 1), 0, 359); hsv_dirty = true; pick_apply(); }   // mouse on the hue bar
static void slider_set(int x) {                     // move the dragged slider to the mouse x
    if (!d_pv) return;
    int v = d_mn + (x - d_x - 5) * (d_mx - d_mn) / imax(1, d_w - 10);
    *d_pv = clampi(v, d_mn, d_mx);
    if (d_sc == 2) { comp_update(0, 0, cw, ch); view_all(); }
    else if (d_sc >= 10 && adj_live) adj_preview();
}
// Mouse pressed on the picture area with the current tool.
static void canvas_press(int x, int y) {
    int cx, cy; to_canvas(x, y, &cx, &cy);
    bool paint = tool == T_BRUSH || tool == T_PENCIL || tool == T_ERASER || tool == T_FILL || tool == T_LINE || tool == T_RECT || tool == T_ELLIPSE || tool == T_TEXT;
    if (paint && !L[act].vis) { say("The layer is hidden", true); return; }
    int ccx = clampi(cx, 0, cw - 1), ccy = clampi(cy, 0, ch - 1);
    st_x = cur_x = ccx; st_y = cur_y = ccy;
    switch (tool) {
    case T_BRUSH: case T_PENCIL: case T_ERASER:
        if (!ss_begin()) return;
        last_x = cx; last_y = cy; drag = DK_CANVAS; stroke_to(cx, cy); break;
    case T_FILL: if (cx >= 0 && cy >= 0 && cx < cw && cy < ch) flood_fill(cx, cy); break;
    case T_PICK: if (cx >= 0 && cy >= 0 && cx < cw && cy < ch) { set_color(comp[cy * cw + cx]); hsv_dirty = true; } drag = DK_CANVAS; break;
    case T_LINE: case T_RECT: case T_ELLIPSE: if (!ss_begin()) return; drag = DK_CANVAS; shape_draw(); break;
    case T_TEXT: text_begin(ccx, ccy); break;
    case T_SELECT: case T_CROP: text_end(true); sel_on = 0; drag = DK_CANVAS; break;
    case T_MOVE: move_begin(ccx, ccy); if (mv_buf) drag = DK_CANVAS; break;
    case T_ZOOM: zoom_step(opt_zout ? -1 : 1, ccx, ccy); break;
    default: drag = DK_PAN; st_x = x; st_y = y; pan_ox = vox; pan_oy = voy; break;
    }
}
// Mouse dragged (button down) after canvas_press.
static void canvas_drag(int x, int y) {
    int cx, cy; to_canvas(x, y, &cx, &cy);
    int ccx = clampi(cx, 0, cw - 1), ccy = clampi(cy, 0, ch - 1);
    switch (tool) {
    case T_BRUSH: case T_PENCIL: case T_ERASER: if (ss_on && (cx != last_x || cy != last_y)) stroke_to(cx, cy); break;
    case T_PICK: if (cx >= 0 && cy >= 0 && cx < cw && cy < ch) { set_color(comp[cy * cw + cx]); hsv_dirty = true; } break;
    case T_LINE: case T_RECT: case T_ELLIPSE: if (ss_on && (ccx != cur_x || ccy != cur_y)) { cur_x = ccx; cur_y = ccy; shape_draw(); } break;
    case T_SELECT: case T_CROP: cur_x = ccx; cur_y = ccy; sel_set(imin(st_x, cur_x), imin(st_y, cur_y), imax(st_x, cur_x) + 1, imax(st_y, cur_y) + 1); break;
    case T_MOVE: move_to(cx, cy); break;
    default: break;
    }
}

// ---------------------------------------------------------------- input: mouse and keyboard
static int find_hit(int x, int y, int from) {       // topmost registered rectangle under (x,y), searching from index "from" upwards
    for (int i = nh - 1; i >= from; i--) { const Hit* h = &hits[i]; if (x >= h->x && x < h->x + h->w && y >= h->y && y < h->y + h->h) return i; }
    return -1;
}
// Runs the thing a hit rectangle stands for (button, slider, colour square ...).
static void exec_hit(int i, int x, int y) {
    Hit h = hits[i];
    if (h.act == A_SLIDER) {
        if (h.sc == 101) { drag = DK_SV; sv_set(x, y); return; }
        if (h.sc == 102) { drag = DK_HUE; hue_set(y); return; }
        drag = DK_SLIDER; d_pv = h.pv; d_mn = h.mn; d_mx = h.mx; d_x = h.x; d_w = h.w; d_sc = h.sc;
        slider_set(x);
        return;
    }
    do_action(h.act, h.arg);
}
static bool p_click(GWin* w, int x, int y) {
    (void)w;
    drag = DK_NONE;
    if (!inited) return false;
    int i;
    if (dlg != D_NONE) { i = find_hit(x, y, floor_modal); if (i >= 0) exec_hit(i, x, y); return true; }
    if (menu_open >= 0) {
        i = find_hit(x, y, floor_menu);
        if (i >= 0) { exec_hit(i, x, y); return true; }
        int m = find_hit(x, y, 0);
        menu_open = -1;
        if (m >= 0 && hits[m].act == A_MENU) exec_hit(m, x, y);
        return true;
    }
    i = find_hit(x, y, 0);
    if (i >= 0) { exec_hit(i, x, y); return true; }
    if (x >= VX && x < VX + VW && y >= VY && y < VY + VH) { msg[0] = 0; canvas_press(x, y); }
    return true;
}
static bool p_move(GWin* w, int x, int y, bool left) {
    (void)w;
    if (!inited) return false;
    int ovx = hov_vx, ovy = hov_vy;
    hov_vx = x; hov_vy = y;
    int cx, cy; to_canvas(x, y, &cx, &cy);
    int ohx = hov_x; hov_x = (x >= VX && x < VX + VW && y >= VY && y < VY + VH && cx >= 0 && cy >= 0 && cx < cw && cy < ch) ? cx : -1; hov_y = hov_x >= 0 ? cy : -1;
    if (!left || drag == DK_NONE) {
        if (dlg == D_NONE && menu_open < 0) {
            if (tool == T_BRUSH || tool == T_PENCIL || tool == T_ERASER) { hover_damage(ovx, ovy); hover_damage(x, y); } else if (ovx != x || ovy != y) { damage_client(ovx - 8, ovy - 8, 17, 17); damage_client(x - 8, y - 8, 17, 17); }
            if (hov_x != ohx || hov_x >= 0) damage_client(480, ST_Y, 220, PH - ST_Y);
        } else if (menu_open >= 0) damage_client(0, 0, 400, 260);
        return false;
    }
    switch (drag) {
    case DK_SLIDER: slider_set(x); return true;
    case DK_SV: sv_set(x, y); return true;
    case DK_HUE: hue_set(y); return true;
    case DK_PAN: vox = pan_ox + (x - st_x); voy = pan_oy + (y - st_y); view_clamp(); view_all(); return true;
    case DK_CANVAS:
        canvas_drag(x, y);
        if (tool == T_SELECT || tool == T_CROP || tool == T_PICK) return true;
        if (pb1 != 1 << 20 || bx1 > bx0) damage_canvas_rect(imin(pb0, bx0), imin(pb1, by0), imax(pb2, bx1), imax(pb3, by1));
        hover_damage(ovx, ovy); hover_damage(x, y); damage_client(480, ST_Y, 220, PH - ST_Y);
        return false;
    default: return false;
    }
}
static bool p_release(GWin* w, int x, int y) {
    (void)w; (void)x; (void)y;
    int d = drag; drag = DK_NONE;
    if (d == DK_SLIDER && d_sc >= 10 && !adj_live) adj_preview();
    if (d == DK_CANVAS) {
        switch (tool) {
        case T_BRUSH: case T_PENCIL: case T_ERASER: case T_LINE: case T_RECT: case T_ELLIPSE: ss_end(true); break;
        case T_MOVE: move_end(); break;
        case T_SELECT: case T_CROP: if (cur_x == st_x && cur_y == st_y) sel_on = 0; break;
        default: break;
        }
    }
    d_pv = 0;
    return true;
}
static int tool_for_key(int k) {                    // single-key tool shortcuts
    switch (k) {
    case 'b': return T_BRUSH; case 'p': return T_PENCIL; case 'e': return T_ERASER; case 'g': return T_FILL; case 'i': return T_PICK;
    case 'l': return T_LINE; case 'r': return T_RECT; case 'o': return T_ELLIPSE; case 't': return T_TEXT; case 'm': return T_SELECT;
    case 'v': return T_MOVE; case 'c': return T_CROP; case 'z': return T_ZOOM; case 'h': return T_HAND;
    default: return -1;
    }
}
static void pan_by(int dx, int dy) { vox += dx; voy += dy; view_clamp(); view_all(); }
static bool p_key(GWin* w, int key) {
    (void)w;
    if (!inited) return false;
    if (dlg != D_NONE) {                            // keys go to the open dialog
        if (key == 27) { do_action(A_CANCEL, 0); return true; }
        if (key == 13) { do_action(A_OK, 0); return true; }
        if (dlg == D_PROMPT) {
            if (key == 8 && plen > 0) pbuf[--plen] = 0;
            else if (key >= 32 && key < 127 && plen < (pkind == 0 ? 15 : 8)) { pbuf[plen++] = (char)key; pbuf[plen] = 0; }
        } else if (dlg == D_OPEN || dlg == D_SAVE) {
            int l = slen(fname);
            if (key == 8 && l > 0) fname[l - 1] = 0;
            else if (key >= 32 && key < 127 && key != '/' && key != '\\' && l < 40) { fname[l] = (char)key; fname[l + 1] = 0; }
            else if ((key == 1 || key == 2) && fcnt) {
                int v = fsel < 0 ? (key == 2 ? 0 : fcnt - 1) : clampi(fsel + (key == 2 ? 1 : -1), 0, fcnt - 1);
                fsel = v; if (v < fscroll) fscroll = v; if (v >= fscroll + FROWS) fscroll = v - FROWS + 1;
                int idx = fidx[v]; if (idx >= 0 && !(fe[idx].attr & FAT_DIR)) scpy(fname, fe[idx].name, 48);
            }
        }
        return true;
    }
    if (menu_open >= 0) { menu_open = -1; if (key == 27) return true; }
    if (txt_on) {                                   // typing a text on the picture
        if (key == 27) { text_end(false); return true; }
        if (key == 9) { text_end(true); return true; }
        if (key == 8) { if (txt_len > 0) { txt_len--; txt[txt_len] = 0; text_redraw(); } return true; }
        if ((key >= 32 && key < 127 && txt_len < TXT_MAX) || (key == 13 && txt_len < TXT_MAX)) { txt[txt_len++] = key == 13 ? (char)10 : (char)key; txt[txt_len] = 0; text_redraw(); return true; }
        return true;
    }
    int t = tool_for_key(key);
    if (t >= 0) { new_tool(t); return true; }
    switch (key) {
    case 'x': do_action(A_SWAP, 0); return true;
    case '[': opt_size = clampi(opt_size - (opt_size > 20 ? 5 : 1), 1, 100); return true;
    case ']': opt_size = clampi(opt_size + (opt_size >= 20 ? 5 : 1), 1, 100); return true;
    case '+': case '=': do_action(A_ZIN, 0); return true;
    case '-': do_action(A_ZOUT, 0); return true;
    case '0': do_action(A_FIT, 0); return true;
    case '1': do_action(A_Z100, 0); return true;
    case 'u': do_action(A_UNDO, 0); return true;
    case 'y': do_action(A_REDO, 0); return true;
    case 'a': do_action(A_SELALL, 0); return true;
    case 'd': do_action(A_DESEL, 0); return true;
    case 'n': do_action(A_NEW, 0); return true;
    case 'f': do_action(A_OPEN, 0); return true;
    case 's': do_action(A_SAVE, 0); return true;
    case 16: do_action(A_CLEAR, 0); return true;
    case 13: if (tool == T_CROP || tool == T_SELECT) { if (tool == T_CROP) do_crop(); return true; } return false;
    case 27: sel_on = 0; return true;
    case 1: pan_by(0, 40); return true;
    case 2: pan_by(0, -40); return true;
    case 3: pan_by(40, 0); return true;
    case 4: pan_by(-40, 0); return true;
    default: return false;
    }
}
static void p_init(GWin* w) {
    (void)w;
    if (inited) return;
    view = (unsigned int*)kmalloc(VW * VH * 4); hsvimg = (unsigned int*)kmalloc(HSV_N * HSV_N * 4);
    if (!view || !hsvimg) { kfree(view); kfree(hsvimg); view = 0; hsvimg = 0; return; }
    for (int i = 0; i < VW * VH; i++) view[i] = BGVIEW;
    inited = true; tool = T_BRUSH; dlg = D_NONE; menu_open = -1; drag = DK_NONE; fg = 0x000000; bg = 0xFFFFFF; edit_bg = false; rgb_hsv(fg); hsv_dirty = true;
    msg[0] = 0; docpath[0] = 0; ss_on = false; txt_on = false; mv_buf = 0; hov_x = hov_y = -1; hov_vx = hov_vy = -1000;
    if (!doc_new(800, 600, 0)) inited = false;
}
static void p_close(GWin* w) {                      // free everything (the window may be opened again later)
    (void)w;
    if (mv_buf) { kfree(mv_buf); mv_buf = 0; }
    ss_on = false; txt_on = false;
    doc_free();
    kfree(comp); kfree(orig); kfree(mask); kfree(view); kfree(hsvimg); kfree(fe);
    comp = 0; orig = 0; mask = 0; view = 0; hsvimg = 0; fe = 0; aux_cap = 0; inited = false; dlg = D_NONE;
}

const GApp gapp_image = { "Photo Lab", icon16_paint, PW, PH, p_init, p_draw, p_click, p_move, p_release, p_key, 0, p_close };
