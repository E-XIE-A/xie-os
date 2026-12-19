// Photo Lab effects: brightness/contrast, hue/saturation, invert, grayscale, sepia, threshold, posterize, blurs, sharpen, edge detect, emboss, flips.
// Every effect only touches colours of the rectangle it is given and keeps the alpha (see-through) value of each pixel, except the flips (they move whole pixels).
#pragma GCC optimize ("Os")
#include "gapp_image_fx.h"

void* kmalloc(unsigned int size);
void kfree(void* p);

static int clamp255(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }   // keep a colour value inside 0..255
static unsigned int pack(unsigned int a, int r, int g, int b) { return (a << 24) | ((unsigned)clamp255(r) << 16) | ((unsigned)clamp255(g) << 8) | (unsigned)clamp255(b); }   // build 0xAARRGGBB

// Converts red/green/blue (0..255) to hue (0..359), saturation (0..255), value (0..255). Whole numbers only.
static void rgb2hsv(int r, int g, int b, int* h, int* s, int* v) {
    int mx = r > g ? (r > b ? r : b) : (g > b ? g : b), mn = r < g ? (r < b ? r : b) : (g < b ? g : b), d = mx - mn;
    *v = mx; *s = mx ? d * 255 / mx : 0;
    int hh = 0;
    if (d) {
        if (mx == r) hh = 60 * (g - b) / d; else if (mx == g) hh = 120 + 60 * (b - r) / d; else hh = 240 + 60 * (r - g) / d;
        if (hh < 0) hh += 360;
    }
    *h = hh;
}
// The opposite: hue/saturation/value back to red/green/blue.
static void hsv2rgb(int h, int s, int v, int* r, int* g, int* b) {
    h %= 360; if (h < 0) h += 360;
    int i = h / 60, f = (h % 60) * 255 / 60;
    int p = v * (255 - s) / 255, q = v * (255 - s * f / 255) / 255, t = v * (255 - s * (255 - f) / 255) / 255;
    switch (i) { case 0: *r = v; *g = t; *b = p; break; case 1: *r = q; *g = v; *b = p; break; case 2: *r = p; *g = v; *b = t; break;
                 case 3: *r = p; *g = q; *b = v; break; case 4: *r = t; *g = p; *b = v; break; default: *r = v; *g = p; *b = q; }
}
// Brightness of a colour (0..255), weighting green most because the eye sees it best.
static int lum(unsigned int c) { return (int)((((c >> 16) & 255) * 77 + ((c >> 8) & 255) * 151 + (c & 255) * 28) >> 8); }

// Box blur of radius r over the rectangle: first along rows into tmp, then along columns back. Colours are weighted by alpha so see-through edges do not turn dark.
static bool box_blur(unsigned int* px, int stride, int x, int y, int w, int h, int r) {
    if (r < 1) return true;
    unsigned int* tmp = (unsigned int*)kmalloc((unsigned)w * (unsigned)h * 4);
    int* line = (int*)kmalloc((unsigned)((w > h ? w : h) + 2) * 4 * 4);       // one row or column of premultiplied colours, 4 ints per pixel
    if (!tmp || !line) { kfree(tmp); kfree(line); return false; }
    int n = 2 * r + 1;
    for (int pass = 0; pass < 2; pass++) {
        int len = pass == 0 ? w : h, lines = pass == 0 ? h : w;
        for (int l = 0; l < lines; l++) {
            for (int i = 0; i < len; i++) {                                   // load one line (premultiplied)
                unsigned int c = pass == 0 ? px[(y + l) * stride + x + i] : tmp[i * w + l];
                int a = (int)(c >> 24);
                line[i * 4] = a; line[i * 4 + 1] = (int)((c >> 16) & 255) * a / 255; line[i * 4 + 2] = (int)((c >> 8) & 255) * a / 255; line[i * 4 + 3] = (int)(c & 255) * a / 255;
            }
            int sum[4] = { 0, 0, 0, 0 };
            for (int k = -r; k <= r; k++) { int j = k < 0 ? 0 : (k >= len ? len - 1 : k); for (int c = 0; c < 4; c++) sum[c] += line[j * 4 + c]; }
            for (int i = 0; i < len; i++) {
                int a = sum[0] / n;
                int rr = sum[1] / n, gg = sum[2] / n, bb = sum[3] / n;
                if (a > 0) { rr = rr * 255 / a; gg = gg * 255 / a; bb = bb * 255 / a; }
                unsigned int out = pack((unsigned)a, rr, gg, bb);
                if (pass == 0) tmp[l * w + i] = out; else px[(y + i) * stride + x + l] = out;
                int add = i + r + 1 >= len ? len - 1 : i + r + 1, sub = i - r < 0 ? 0 : i - r;
                for (int c = 0; c < 4; c++) sum[c] += line[add * 4 + c] - line[sub * 4 + c];
            }
        }
    }
    kfree(tmp); kfree(line);
    return true;
}
// 3x3 filters that look at the neighbours: sharpen, edge detect and emboss.
static bool convolve(int fx, unsigned int* px, int stride, int x, int y, int w, int h) {
    unsigned int* src = (unsigned int*)kmalloc((unsigned)w * (unsigned)h * 4);
    if (!src) return false;
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) src[j * w + i] = px[(y + j) * stride + x + i];
    static const signed char emb[9] = { -2, -1, 0, -1, 1, 1, 0, 1, 2 };
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
        unsigned int c = src[j * w + i];
        int nb[9], k = 0;                                                       // the 3x3 block around the pixel (edges repeat)
        for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
            int xx = i + dx, yy = j + dy;
            xx = xx < 0 ? 0 : (xx >= w ? w - 1 : xx); yy = yy < 0 ? 0 : (yy >= h ? h - 1 : yy);
            nb[k++] = (int)(src[yy * w + xx] & 0xFFFFFF);
        }
        unsigned int al = c >> 24, out;
        if (fx == FX_SHARPEN) {
            int rgb[3];
            for (int ch = 0; ch < 3; ch++) {
                int sh = 16 - 8 * ch;
                int v = 5 * ((nb[4] >> sh) & 255) - ((nb[1] >> sh) & 255) - ((nb[3] >> sh) & 255) - ((nb[5] >> sh) & 255) - ((nb[7] >> sh) & 255);
                rgb[ch] = v;
            }
            out = pack(al, rgb[0], rgb[1], rgb[2]);
        } else if (fx == FX_EDGE) {
            int l[9]; for (k = 0; k < 9; k++) l[k] = lum((unsigned)nb[k]);
            int gx = -l[0] - 2 * l[3] - l[6] + l[2] + 2 * l[5] + l[8], gy = -l[0] - 2 * l[1] - l[2] + l[6] + 2 * l[7] + l[8];
            int m = (gx < 0 ? -gx : gx) + (gy < 0 ? -gy : gy);
            out = pack(al, m, m, m);
        } else {
            int s = 0; for (k = 0; k < 9; k++) s += emb[k] * lum((unsigned)nb[k]);
            out = pack(al, s + 128, s + 128, s + 128);
        }
        px[(y + j) * stride + x + i] = out;
    }
    kfree(src);
    return true;
}

bool fx_run(int fx, unsigned int* px, int stride, int x, int y, int w, int h, int a, int b, int c) {
    if (w <= 0 || h <= 0) return true;
    if (fx == FX_BOX) return box_blur(px, stride, x, y, w, h, a);
    if (fx == FX_GAUSS) {                                                      // "gaussian-ish": three small box blurs in a row look like a gaussian
        int r = (a * 2 + 2) / 3; if (r < 1) r = 1;
        for (int i = 0; i < 3; i++) if (!box_blur(px, stride, x, y, w, h, r)) return false;
        return true;
    }
    if (fx == FX_SHARPEN || fx == FX_EDGE || fx == FX_EMBOSS) return convolve(fx, px, stride, x, y, w, h);
    if (fx == FX_FLIPH) {
        for (int j = 0; j < h; j++) { unsigned int* r = px + (y + j) * stride + x; for (int i = 0; i < w / 2; i++) { unsigned int t = r[i]; r[i] = r[w - 1 - i]; r[w - 1 - i] = t; } }
        return true;
    }
    if (fx == FX_FLIPV) {
        for (int j = 0; j < h / 2; j++) { unsigned int* r1 = px + (y + j) * stride + x; unsigned int* r2 = px + (y + h - 1 - j) * stride + x; for (int i = 0; i < w; i++) { unsigned int t = r1[i]; r1[i] = r2[i]; r2[i] = t; } }
        return true;
    }
    unsigned char lut[256];                                                    // brightness/contrast, posterize: one table lookup per colour value
    if (fx == FX_BRIGHT) {
        int f = b >= 0 ? 256 + b * 768 / 100 : 256 * (100 + b) / 100;          // contrast factor in 1/256ths (up to 4x)
        for (int v = 0; v < 256; v++) lut[v] = (unsigned char)clamp255(((v - 128) * f >> 8) + 128 + a * 255 / 100);
    } else if (fx == FX_POSTER) {
        int n = a < 2 ? 2 : (a > 16 ? 16 : a);
        for (int v = 0; v < 256; v++) { int q = (v * (n - 1) + 127) / 255; lut[v] = (unsigned char)(q * 255 / (n - 1)); }
    }
    for (int j = 0; j < h; j++) {
        unsigned int* row = px + (y + j) * stride + x;
        for (int i = 0; i < w; i++) {
            unsigned int p = row[i], al = p >> 24;
            int r = (int)((p >> 16) & 255), g = (int)((p >> 8) & 255), bl = (int)(p & 255);
            switch (fx) {
            case FX_BRIGHT: case FX_POSTER: r = lut[r]; g = lut[g]; bl = lut[bl]; break;
            case FX_INVERT: r = 255 - r; g = 255 - g; bl = 255 - bl; break;
            case FX_GRAY: r = g = bl = lum(p); break;
            case FX_SEPIA: { int nr = (r * 101 + g * 197 + bl * 48) >> 8, ng = (r * 89 + g * 176 + bl * 43) >> 8, nb = (r * 70 + g * 137 + bl * 34) >> 8; r = nr; g = ng; bl = nb; break; }
            case FX_THRESH: r = g = bl = lum(p) >= a ? 255 : 0; break;
            case FX_HUESAT: {
                int hh, ss, vv; rgb2hsv(r, g, bl, &hh, &ss, &vv);
                hh += a;
                ss = b >= 0 ? ss + (255 - ss) * b / 100 : ss * (100 + b) / 100;
                if (c >= 0) { vv = vv + (255 - vv) * c / 100; ss = ss * (100 - c / 2) / 100; } else vv = vv * (100 + c) / 100;
                hsv2rgb(hh, clamp255(ss), clamp255(vv), &r, &g, &bl); break; }
            default: break;
            }
            row[i] = pack(al, r, g, bl);
        }
    }
    return true;
}
