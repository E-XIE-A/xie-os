// XIE video files on the media disk ("XVID" container: a list of JPEG pictures + one block of 16-bit PCM sound).
#ifndef GFX_VIDEO_H
#define GFX_VIDEO_H

#define VID_MAX_W 640
#define VID_MAX_H 360

struct VideoInfo { int w, h, fps; unsigned int frames; };

bool video_info(int track, VideoInfo* v);                          // reads the header of video track "track"
// decodes picture number "frame" into out (0x00RRGGBB, "stride" pixels per row, at least VID_MAX_W x VID_MAX_H big)
bool video_decode(int track, unsigned int frame, unsigned int* out, int stride, int* w, int* h);

#endif
