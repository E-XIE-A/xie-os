#pragma once
// Intel HD Audio for XIE: the sound chip in almost every PC and laptop. Polled, playback only.
// gfx_audio.cpp keeps a 64 KB "source ring" with the sound of the file. This driver copies it into its own ring at 44100 Hz stereo
// (changing the sample rate on the way), and the chip plays that ring in a loop.
bool hda_init();                                   // looks for a chip once; true = ready to play
void hda_start(const unsigned char* src, unsigned int src_size, unsigned int rate, unsigned int chans, unsigned int written);   // 16-bit samples
void hda_feed(unsigned int written);               // written = how many bytes were put into the source ring so far
unsigned int hda_pos();                            // how far the chip has played, as a place in the source ring (bytes)
void hda_pause(bool on);
void hda_stop();
void hda_volume(int v);                            // 0..15
int  hda_report(char* out, int max);               // text for the hwinfo command
