// XIE video container ("XVID"), written by tools/pack_media.py:
//   bytes 0..511 header : "XVID", width(u16), height(u16), fps(u16), 0(u16), frames(u32), audio_offset(u32), audio_bytes(u32),
//                         sample_rate(u32), channels(u32), index_offset(u32)
//   index               : frames+1 numbers (u32): where each JPEG picture starts (the last one marks the end of the last picture)
//   pictures            : one baseline JPEG per frame
//   sound               : raw 16-bit PCM (played by gfx_audio.cpp; the audio clock drives the picture, so they stay in sync)
#include "gfx.h"
#include "gfx_audio.h"
#include "gfx_video.h"
#include "gfx_jpeg.h"

#define CBUF_MAX 0x40000
#ifdef UAPP_BUILD
static unsigned char cbuf[CBUF_MAX];                              // compressed picture (inside the app's own box)
#else
static unsigned char* const cbuf = (unsigned char*)0x2990000;     // compressed picture (high RAM, see the note in gapp_paint.cpp)
#endif

static unsigned int u32le(const unsigned char* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((unsigned int)p[3] << 24); }

bool video_info(int track, VideoInfo* v) {
    unsigned char hd[40];
    const MediaEntry* e = media_entry(track);
    if (!e || e->kind != 1 || !media_read(track, 0, hd, 40)) return false;
    if (u32le(hd) != 0x44495658) return false;                    // "XVID"
    v->w = hd[4] | (hd[5] << 8); v->h = hd[6] | (hd[7] << 8); v->fps = hd[8] | (hd[9] << 8);
    v->frames = u32le(hd + 12);
    return v->w > 0 && v->h > 0 && v->fps > 0 && v->frames > 0;
}

bool video_decode(int track, unsigned int frame, unsigned int* out, int stride, int* w, int* h) {
    unsigned char hd[40];
    if (!media_read(track, 0, hd, 40)) return false;
    unsigned int frames = u32le(hd + 12), index_off = u32le(hd + 32);
    if (frame >= frames) frame = frames - 1;
    unsigned char ix[8];
    if (!media_read(track, index_off + frame * 4, ix, 8)) return false;
    unsigned int a = u32le(ix), b = u32le(ix + 4);
    if (b <= a || b - a > CBUF_MAX) return false;
    if (!media_read(track, a, cbuf, b - a)) return false;
    return jpeg_decode(cbuf, b - a, out, stride, VID_MAX_W, VID_MAX_H, w, h);
}
