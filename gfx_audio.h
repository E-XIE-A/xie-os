// XIE audio: Sound Blaster 16 driver + the media disk (third IDE drive) + WAV streaming.
#ifndef GFX_AUDIO_H
#define GFX_AUDIO_H

#define MEDIA_MAX 60

// One track of the media disk (84 bytes, 6 per sector; tools/pack_media.py writes exactly this layout)
struct MediaEntry {
    char title[30]; char artist[16]; char album[16];
    unsigned int start, sectors, bytes;            // first cluster of the file on the drive, (unused), size in bytes
    unsigned short rate; unsigned char chans, rating;    // sample rate, 1 or 2 channels, 0..5 stars
    unsigned short seconds, year;
    unsigned char playlists, kind;                 // playlists: bit n set = in playlist n.  kind: 0 = music (.wav), 1 = video (XVID file)
} __attribute__((packed));

bool media_init();                     // reads the track list from the media disk (safe to call again)
const char* media_file(int i);         // file name of a track on the drive
int  media_count();                    // number of tracks (0 = no media disk or empty)
const char* media_name(int i);         // title of track i
const MediaEntry* media_entry(int i);  // all details of track i (0 if out of range)
bool media_read(int track, unsigned int offset, unsigned char* dst, unsigned int n);   // reads n bytes of a file on the media disk
int  media_playlist_count();           // number of playlists (0..4)
const char* media_playlist_name(int i);

// result codes of audio_play()
enum { AUDIO_OK = 0, AUDIO_NO_CARD = 1, AUDIO_NO_MEDIA = 2, AUDIO_BAD_FILE = 3 };
int  audio_play(int track);            // starts a track (stops the current one)
int  audio_play_feed(unsigned rate, unsigned chans, unsigned total_bytes, unsigned start_byte, void (*fn)(unsigned int, unsigned char*, unsigned int));   // plays generated PCM (Video Editor)
void audio_seek(unsigned seconds);     // jump inside the current track
unsigned audio_millis();               // milliseconds played (smooth, for the progress bar)
void audio_levels(unsigned char* out); // 16 spectrum bars 0..255 of what is playing right now (for the visualizer)
void audio_pause(bool on);
void audio_stop();
bool audio_playing();                  // a track is loaded (also true while paused)
bool audio_paused();
int  audio_track();                    // current track or -1
unsigned audio_seconds();              // seconds played
unsigned audio_total_seconds();        // length of the current track
void audio_pump();                     // keeps the DMA ring full: call often (every <= 100 ms) while audio_playing()
void audio_set_volume(int v);          // 0..15
int  audio_volume();
bool audio_card_found();               // true after a Sound Blaster 16 was detected

#endif
