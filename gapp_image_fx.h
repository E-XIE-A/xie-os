// Photo Lab pixel effects (adjustments and filters). Works on a rectangle of a 0xAARRGGBB picture. See docs/photo-lab.md.
#ifndef GAPP_IMAGE_FX_H
#define GAPP_IMAGE_FX_H

enum { FX_BRIGHT, FX_HUESAT, FX_INVERT, FX_GRAY, FX_SEPIA, FX_THRESH, FX_POSTER, FX_BOX, FX_GAUSS, FX_SHARPEN, FX_EDGE, FX_EMBOSS, FX_FLIPH, FX_FLIPV };

// Runs effect "fx" on the w*h rectangle at (x,y) of the picture px (stride = pixels per row). a,b,c are the effect's settings:
//   FX_BRIGHT a=brightness -100..100 b=contrast -100..100      FX_HUESAT a=hue -180..180 b=saturation -100..100 c=lightness -100..100
//   FX_THRESH a=level 0..255   FX_POSTER a=levels 2..16        FX_BOX / FX_GAUSS a=radius
// Returns false only when memory ran out (the picture is then left unchanged).
bool fx_run(int fx, unsigned int* px, int stride, int x, int y, int w, int h, int a, int b, int c);

#endif
