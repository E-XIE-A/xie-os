// XIE audio driver.
//
//  * Two sound cards: Sound Blaster 16 (old, QEMU) and Intel HD Audio (every PC since about 2005, gfx_hda.cpp). XIE takes the first one it finds.
//  * Sound card: Sound Blaster 16 (QEMU: -device sb16,audiodev=snd0). Base port 0x220, 16-bit DMA channel 5.
//  * Playback uses a 64 KB ring buffer in RAM at 0x200000 that the card reads over DMA in a loop ("auto-init").
//    There is NO interrupt handler: audio_pump() asks the DMA chip where the card is, and refills the part it already played.
//  * Tracks live on the media disk (third IDE drive = secondary master, ports 0x170..): sector 0 is a directory, the files
//    are plain .wav files (16-bit PCM, mono or stereo) stored one after another. tools/pack_media.py builds that disk.
#include "gfx.h"
#include "gfx_audio.h"
#include "gfx_fat.h"
#include "gfx_hda.h"

static inline unsigned char inb(unsigned short port) {
    unsigned char v; asm volatile ("inb %1, %0" : "=a"(v) : "Nd"(port)); return v;
}
static inline void outb(unsigned short port, unsigned char v) {
    asm volatile ("outb %0, %1" : : "a"(v), "Nd"(port));
}
static inline unsigned short inw(unsigned short port) {
    unsigned short v; asm volatile ("inw %1, %0" : "=a"(v) : "Nd"(port)); return v;
}
extern volatile unsigned int ticks;      // 100 per second (kernel.cpp)

// ================= media library (files on the FAT32 data drive) =================
// Music lives in /Music (.wav), videos in /Videos (.xvd). An optional library.txt in each folder describes the files:
//     #playlists: Coding music, Late night, Road trip
//     File name.wav | Title | Artist | Album | Year | Stars (0-5) | playlist numbers, e.g. 1,3
// Without it the title is the file name. tools/pack_media.py converts ordinary music/video files into .wav / .xvd.
static MediaEntry m_ent[MEDIA_MAX];
static int m_count = 0;
static char m_file[MEDIA_MAX][40];                      // the file name of each track on the drive
static int m_plcount = 0;
static char m_plname[4][16];
static unsigned short m_sec[256];                       // one sector of the file being streamed
static FatCursor a_cur = { 0, 0, 0 };                   // read position of the music stream

static int cstr_len(const char* s) { int n = 0; while (s[n]) n++; return n; }
static bool ends_with_nocase(const char* s, const char* ext) {
    int a = cstr_len(s), b = cstr_len(ext);
    if (a < b) return false;
    for (int i = 0; i < b; i++) { char x = s[a - b + i], y = ext[i]; if (x >= 'A' && x <= 'Z') x = (char)(x + 32); if (x != y) return false; }
    return true;
}
static bool eq_nocase2(const char* a, const char* b) {
    while (*a && *b) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x = (char)(x + 32); if (y >= 'A' && y <= 'Z') y = (char)(y + 32); if (x != y) return false; a++; b++; }
    return *a == 0 && *b == 0;
}
static void copy_n(char* dst, const char* src, int n) { int i = 0; for (; i < n - 1 && src[i]; i++) dst[i] = src[i]; for (; i < n; i++) dst[i] = 0; }

static char lib_text[2][6144];                         // library.txt of /Music and /Videos
static int  lib_len[2];
// finds the line for "file" in lib_text[which]; fills fields (trimmed) and returns true
static bool lib_line(int which, const char* file, char f[7][48]) {
    const char* t = lib_text[which]; int n = lib_len[which];
    int pos = 0;
    while (pos < n) {
        int end = pos; while (end < n && t[end] != '\n') end++;
        int len = end - pos; if (len > 0 && t[pos + len - 1] == '\r') len--;
        if (len > 0 && t[pos] != '#') {
            int fld = 0, k = 0;
            for (int i = 0; i < 7; i++) f[i][0] = 0;
            for (int i = pos; i < pos + len; i++) {
                if (t[i] == '|') { f[fld][k] = 0; if (++fld >= 7) break; k = 0; continue; }
                if (k < 47) f[fld][k++] = t[i];
            }
            if (fld < 7) f[fld][k] = 0;
            for (int i = 0; i < 7; i++) {                // trim spaces
                int l = cstr_len(f[i]); while (l > 0 && f[i][l - 1] == ' ') f[i][--l] = 0;
                int s = 0; while (f[i][s] == ' ') s++;
                if (s) { int j = 0; while (f[i][s + j]) { f[i][j] = f[i][s + j]; j++; } f[i][j] = 0; }
            }
            if (eq_nocase2(f[0], file)) return true;
        }
        pos = end + 1;
    }
    return false;
}
static int to_int(const char* s) { int v = 0; while (*s >= '0' && *s <= '9') v = v * 10 + (*s++ - '0'); return v; }

static void load_lib(int which, const char* path) {
    lib_len[which] = 0;
    unsigned int got = 0;
    if (fat_read_file(path, lib_text[which], sizeof(lib_text[which]) - 1, &got)) lib_len[which] = (int)got;
}

static bool add_track(int which, const FatEntry& fe, bool video) {
    if (m_count >= MEDIA_MAX) return false;
    MediaEntry* e = &m_ent[m_count];
    for (unsigned i = 0; i < sizeof(*e); i++) ((char*)e)[i] = 0;
    e->start = fe.cluster; e->bytes = fe.size; e->kind = video ? 1 : 0;
    copy_n(m_file[m_count], fe.name, 40);
    FatCursor c = { 0, 0, 0 };
    static unsigned char hd[512];
    if (fat_read(&c, fe.cluster, fe.size, 0, hd, 512) < 44) return false;
    if (video) {
        if (*(unsigned int*)hd != 0x44495658) return false;                               // "XVID"
        unsigned int fps = hd[8] | (hd[9] << 8), frames = *(unsigned int*)(hd + 12);
        e->rate = (unsigned short)*(unsigned int*)(hd + 24); e->chans = (unsigned char)*(unsigned int*)(hd + 28);
        e->seconds = (unsigned short)(fps ? frames / fps : 0);
    } else {
        if (*(unsigned int*)hd != 0x46464952 || *(unsigned int*)(hd + 8) != 0x45564157) return false;   // "RIFF" ... "WAVE"
        unsigned int off = 12, rate = 0, chans = 0, bits = 0, fmt = 0, dlen = 0;
        while (off + 8 <= 500) {
            unsigned int id = *(unsigned int*)(hd + off), len = *(unsigned int*)(hd + off + 4);
            if (id == 0x20746D66) { fmt = hd[off + 8] | (hd[off + 9] << 8); chans = hd[off + 10] | (hd[off + 11] << 8); rate = *(unsigned int*)(hd + off + 12); bits = hd[off + 22] | (hd[off + 23] << 8); }
            else if (id == 0x61746164) { dlen = len; break; }
            off += 8 + len + (len & 1);
        }
        if (fmt != 1 || bits != 16 || rate == 0 || rate > 44100 || (chans != 1 && chans != 2) || dlen == 0) return false;
        e->rate = (unsigned short)rate; e->chans = (unsigned char)chans;
        if (dlen > fe.size) dlen = fe.size;
        e->seconds = (unsigned short)(dlen / (rate * chans * 2));
    }
    // title: file name without extension, overridden by library.txt
    char title[48]; copy_n(title, fe.name, 48);
    for (int i = cstr_len(title) - 1; i > 0; i--) if (title[i] == '.') { title[i] = 0; break; }
    copy_n(e->title, title, 30); copy_n(e->artist, video ? "Unknown studio" : "Unknown artist", 16); copy_n(e->album, video ? "Videos" : "Unknown album", 16);
    char f[7][48];
    if (lib_line(which, fe.name, f)) {
        if (f[1][0]) copy_n(e->title, f[1], 30);
        if (f[2][0]) copy_n(e->artist, f[2], 16);
        if (f[3][0]) copy_n(e->album, f[3], 16);
        e->year = (unsigned short)to_int(f[4]);
        int st = to_int(f[5]); e->rating = (unsigned char)(st > 5 ? 5 : st);
        for (const char* p = f[6]; *p; p++) if (*p >= '1' && *p <= '4') e->playlists |= (unsigned char)(1 << (*p - '1'));
    }
    m_count++;
    return true;
}

bool media_init() {
    m_count = 0; m_plcount = 0;
    if (!fat_ok()) return false;
    load_lib(0, "/Music/library.txt"); load_lib(1, "/Videos/library.txt");
    // playlist names come from the "#playlists:" line of either library.txt
    for (int w = 0; w < 2 && m_plcount == 0; w++) {
        const char* t = lib_text[w]; int n = lib_len[w];
        for (int pos = 0; pos < n && m_plcount == 0;) {
            int end = pos; while (end < n && t[end] != '\n') end++;
            const char* key = "#playlists:";
            int k = 0; while (key[k] && pos + k < end && t[pos + k] == key[k]) k++;
            if (!key[k]) {
                int i = pos + k;
                while (i < end && m_plcount < 4) {
                    while (i < end && t[i] == ' ') i++;
                    int j = 0; char nm[16];
                    while (i < end && t[i] != ',' && t[i] != '\r' && j < 15) nm[j++] = t[i++];
                    while (j > 0 && nm[j - 1] == ' ') j--;
                    nm[j] = 0;
                    while (i < end && t[i] != ',') i++;
                    i++;
                    if (j) copy_n(m_plname[m_plcount++], nm, 16);
                }
            }
            pos = end + 1;
        }
    }
    static FatEntry ents[64];
    for (int which = 0; which < 2; which++) {
        FatEntry dir;
        if (!fat_resolve(which ? "/Videos" : "/Music", &dir) || !(dir.attr & FAT_DIR)) continue;
        int n = fat_list(dir.cluster, ents, 64);
        // files named in library.txt come first, in that order; then the rest as they are on the drive
        bool used[64];
        for (int i = 0; i < n; i++) used[i] = false;
        const char* t = lib_text[which]; int len = lib_len[which];
        for (int pos = 0; pos < len;) {
            int end = pos; while (end < len && t[end] != '\n') end++;
            if (t[pos] != '#') {
                char nm[64]; int k = 0;
                for (int i = pos; i < end && t[i] != '|' && k < 63; i++) nm[k++] = t[i];
                while (k > 0 && (nm[k - 1] == ' ' || nm[k - 1] == '\r')) k--;
                nm[k] = 0;
                for (int i = 0; i < n; i++) if (!used[i] && !(ents[i].attr & FAT_DIR) && eq_nocase2(ents[i].name, nm)) { used[i] = true; add_track(which, ents[i], which == 1); }
            }
            pos = end + 1;
        }
        for (int i = 0; i < n; i++) {
            if (used[i] || (ents[i].attr & FAT_DIR)) continue;
            if (which == 0 ? !ends_with_nocase(ents[i].name, ".wav") : !ends_with_nocase(ents[i].name, ".xvd")) continue;
            add_track(which, ents[i], which == 1);
        }
    }
    return true;
}
const char* media_file(int i) { return (i >= 0 && i < m_count) ? m_file[i] : ""; }
int media_count() { return m_count; }
const char* media_name(int i) { return (i >= 0 && i < m_count) ? m_ent[i].title : ""; }
const MediaEntry* media_entry(int i) { return (i >= 0 && i < m_count) ? &m_ent[i] : 0; }
int media_playlist_count() { return m_plcount; }
const char* media_playlist_name(int i) { return (i >= 0 && i < m_plcount) ? m_plname[i] : ""; }

// random access read of a media file (its own cursor, so it never disturbs the music stream)
bool media_read(int track, unsigned int offset, unsigned char* dst, unsigned int n) {
    static FatCursor rc = { 0, 0, 0 };
    if (track < 0 || track >= m_count) return false;
    const MediaEntry* e = &m_ent[track];
    return fat_read(&rc, e->start, e->bytes, offset, dst, n) == (int)n;
}

// ================= Sound Blaster 16 =================
#define SB 0x220
static bool sb_found = false, sb_tried = false;

static void sb_wait_write() { for (int i = 0; i < 100000; i++) if (!(inb(SB + 0xC) & 0x80)) return; }
static void sb_write(unsigned char v) { sb_wait_write(); outb(SB + 0xC, v); }

static bool sb_detect() {
    if (sb_tried) return sb_found;
    sb_tried = true;
    outb(SB + 6, 1);
    for (int i = 0; i < 1000; i++) inb(SB + 6);         // wait about 3 microseconds
    outb(SB + 6, 0);
    for (int i = 0; i < 100000; i++) {
        if (inb(SB + 0xE) & 0x80) {
            if (inb(SB + 0xA) == 0xAA) { sb_found = true; }
            break;
        }
    }
    return sb_found;
}
static bool use_hda = false;                            // true = the sound goes to the HD Audio chip
static bool card_detect() {
    if (sb_detect()) return true;
    use_hda = hda_init();
    return use_hda;
}
bool audio_card_found() { return sb_found || use_hda; }

static int g_volume = 12;
static void sb_mixer(unsigned char reg, unsigned char v) { outb(SB + 4, reg); outb(SB + 5, v); }
void audio_set_volume(int v) {
    if (v < 0) v = 0;
    if (v > 15) v = 15;
    g_volume = v;
    hda_volume(v);
    if (sb_found) { sb_mixer(0x22, (unsigned char)((v << 4) | v)); sb_mixer(0x04, 0xFF); }
}
int audio_volume() { return g_volume; }

// ---- DMA (16-bit channel 5) ----
#define RING_ADDR 0x200000                               // 2 MB: free RAM, below 16 MB, aligned to 128 KB
#define RING_SIZE 65536
static unsigned char* const ring = (unsigned char*)RING_ADDR;

static void dma_start() {
    outb(0xD4, 4 | 1);                                   // mask channel 5 while we program it
    outb(0xD8, 0);                                       // reset the byte flip-flop
    outb(0xD6, 0x59);                                    // channel 5: read-from-memory, auto-init, single mode
    outb(0x8B, (RING_ADDR >> 16) & 0xFF);                // page register
    outb(0xC4, ((RING_ADDR >> 1) & 0xFF));               // address in WORDS, low byte then high byte
    outb(0xC4, ((RING_ADDR >> 9) & 0xFF));
    unsigned int cnt = RING_SIZE / 2 - 1;                // count in words - 1
    outb(0xC6, cnt & 0xFF);
    outb(0xC6, (cnt >> 8) & 0xFF);
    outb(0xD4, 1);                                       // unmask channel 5
}

// where the card is inside the ring, in bytes
static unsigned int dma_pos() {
    if (use_hda) return hda_pos();
    outb(0xD8, 0);
    unsigned int lo = inb(0xC4);
    unsigned int hi = inb(0xC4);
    unsigned int word = (hi << 8) | lo;                  // current address in words
    unsigned int start = (RING_ADDR >> 1) & 0xFFFF;
    return ((word - start) & 0xFFFF) * 2 % RING_SIZE;
}

// ================= WAV streaming =================
static int  cur = -1;                  // current track
static bool paused = false;
static bool running = false;           // DMA + DSP are running
static unsigned int rd_pos;            // next byte of the file (offset from the start of the file)
static unsigned int data_off, data_len, byte_rate;
static unsigned int fed;               // bytes of REAL audio that have been copied into the ring
static unsigned int written;           // all bytes written into the ring (audio + silence)
static unsigned int consumed;          // bytes the card has played since the ring was (re)started
static unsigned int base_bytes;        // audio bytes before that point (non-zero after a seek)
static unsigned int a_rate, a_chans;
static unsigned int last_pos;
static unsigned int wr_off;            // write position inside the ring
static unsigned int m_loaded = 0xFFFFFFFF;   // sector number held in m_sec (relative to the file)

static unsigned char file_byte(unsigned int off) {       // reads one byte of the current file (via the sector cache)
    unsigned int sec = off >> 9;
    if (sec != m_loaded) {
        if (fat_read(&a_cur, m_ent[cur].start, m_ent[cur].bytes, sec * 512, m_sec, 512) <= 0) return 0;
        m_loaded = sec;
    }
    return ((unsigned char*)m_sec)[off & 511];
}
static unsigned int file_u32(unsigned int off) {
    return file_byte(off) | (file_byte(off + 1) << 8) | (file_byte(off + 2) << 16) | ((unsigned int)file_byte(off + 3) << 24);
}
static unsigned int file_u16(unsigned int off) { return file_byte(off) | (file_byte(off + 1) << 8); }

static void (*feeder)(unsigned int, unsigned char*, unsigned int) = 0;   // when set, the sound is made by this function instead of read from a file (Video Editor preview)

static void fill_ring(unsigned int bytes) {              // copy audio (or silence at the end) into the ring
    while (bytes > 0) {
        unsigned int n = bytes;
        if (n > RING_SIZE - wr_off) n = RING_SIZE - wr_off;     // do not run past the end of the ring
        unsigned int real = data_len - fed;
        if (real > n) real = n;
        if (feeder) feeder(rd_pos, ring + wr_off, real);                     // generated sound: ask the callback for bytes rd_pos..rd_pos+real
        else for (unsigned int i = 0; i < real; i++) ring[wr_off + i] = file_byte(rd_pos + i);
        for (unsigned int i = real; i < n; i++) ring[wr_off + i] = 0;
        rd_pos += real; fed += real;
        wr_off = (wr_off + n) % RING_SIZE;
        written += n; bytes -= n;
    }
}

static void sb_halt() {
    if (!running) return;
    if (use_hda) { hda_stop(); running = false; return; }
    sb_write(0xD9);                                      // leave 16-bit auto-init mode
    sb_write(0xD5);                                      // pause 16-bit DMA
    outb(0xD4, 4 | 1);                                   // mask the DMA channel
    running = false;
}

void audio_stop() {
    sb_halt();
    cur = -1; paused = false; m_loaded = 0xFFFFFFFF; feeder = 0;
}

// (re)starts the card from byte offset "off" of the audio data
static void start_stream(unsigned int off) {
    rd_pos = data_off + off; fed = off; written = 0; consumed = 0; last_pos = 0; wr_off = 0;
    fill_ring(RING_SIZE);                                // prime the whole ring before starting
    // --- program the card
    audio_set_volume(g_volume);
    if (use_hda) { hda_start(ring, RING_SIZE, a_rate, a_chans, written); running = true; paused = false; return; }
    sb_write(0xD1);                                      // speaker on
    sb_write(0x41); sb_write((a_rate >> 8) & 0xFF); sb_write(a_rate & 0xFF);   // output sample rate
    dma_start();
    unsigned int words = RING_SIZE / 2 - 1;              // block length in 16-bit samples, minus 1
    sb_write(0xB6);                                      // 16-bit, D/A, auto-init, FIFO on
    sb_write(a_chans == 2 ? 0x30 : 0x10);                // signed samples; 0x20 bit = stereo
    sb_write(words & 0xFF); sb_write((words >> 8) & 0xFF);
    running = true; paused = false;
}

int audio_play(int track) {
    audio_stop();
    if (track < 0 || track >= m_count) return AUDIO_NO_MEDIA;
    if (!card_detect()) return AUDIO_NO_CARD;
    cur = track; m_loaded = 0xFFFFFFFF;
    unsigned int off = 12, chans = 0, rate = 0, bits = 0, fmt = 0;
    data_off = 0; data_len = 0;
    if (m_ent[track].kind == 1) {                        // video: the sound is a raw 16-bit PCM block described in the XVID header
        if (file_u32(0) != 0x44495658) { cur = -1; return AUDIO_BAD_FILE; }       // "XVID"
        data_off = file_u32(16); data_len = file_u32(20); rate = file_u32(24); chans = file_u32(28); fmt = 1; bits = 16;
        off = m_ent[track].bytes;                        // (skips the WAV chunk search below)
    } else if (file_u32(0) != 0x46464952 || file_u32(8) != 0x45564157) { cur = -1; return AUDIO_BAD_FILE; }   // "RIFF" ... "WAVE"
    for (int guard = 0; guard < 16 && off + 8 <= m_ent[track].bytes; guard++) {
        unsigned int id = file_u32(off), len = file_u32(off + 4);
        if (id == 0x20746D66) {                          // "fmt "
            fmt = file_u16(off + 8); chans = file_u16(off + 10); rate = file_u32(off + 12); bits = file_u16(off + 22);
        } else if (id == 0x61746164) {                   // "data"
            data_off = off + 8; data_len = len; break;
        }
        off += 8 + len + (len & 1);
    }
    if (fmt != 1 || bits != 16 || (chans != 1 && chans != 2) || rate < 5000 || rate > 44100 || data_off == 0) { cur = -1; return AUDIO_BAD_FILE; }
    if (data_off + data_len > m_ent[track].bytes) data_len = m_ent[track].bytes - data_off;
    data_len &= ~3u;                                     // whole stereo frames
    byte_rate = rate * chans * 2; a_rate = rate; a_chans = chans;
    base_bytes = 0;
    start_stream(0);
    return AUDIO_OK;
}

// plays sound that is made on the fly: fn(offset, dst, n) must write n bytes (16-bit stereo/mono PCM) of the stream starting at byte "offset".
// total_bytes = length of the whole stream, start_byte = where to begin (multiple of 4). Used by the Video Editor to play its mix.
int audio_play_feed(unsigned rate, unsigned chans, unsigned total_bytes, unsigned start_byte, void (*fn)(unsigned int, unsigned char*, unsigned int)) {
    audio_stop();
    if (!card_detect()) return AUDIO_NO_CARD;
    total_bytes &= ~3u; start_byte &= ~3u;
    if (total_bytes < 8 || start_byte >= total_bytes || rate < 5000 || rate > 44100 || (chans != 1 && chans != 2)) return AUDIO_BAD_FILE;
    cur = 0x4000; feeder = fn; m_loaded = 0xFFFFFFFF;       // 0x4000 = "not a track of the media list"
    data_off = 0; data_len = total_bytes; byte_rate = rate * chans * 2; a_rate = rate; a_chans = chans;
    base_bytes = start_byte;
    start_stream(start_byte);
    return AUDIO_OK;
}

void audio_seek(unsigned seconds) {
    if (cur < 0) return;
    unsigned int off = seconds * byte_rate;
    if (off >= data_len) off = data_len - 4;
    off &= ~3u;
    bool was_paused = paused;
    sb_halt();
    base_bytes = off;
    start_stream(off);
    if (was_paused) audio_pause(true);
}

void audio_pause(bool on) {
    if (!running || on == paused) return;
    if (use_hda) hda_pause(on);
    else sb_write(on ? 0xD5 : 0xD6);                          // pause / continue 16-bit DMA
    paused = on;
}

bool audio_playing() { return cur >= 0; }
bool audio_paused() { return paused; }
int  audio_track() { return cur; }
unsigned audio_total_seconds() { return (cur >= 0 && byte_rate) ? data_len / byte_rate : 0; }
static unsigned int played_bytes() {
    unsigned int c = base_bytes + consumed;
    return c > data_len ? data_len : c;
}
unsigned audio_seconds() { return (cur < 0 || !byte_rate) ? 0 : played_bytes() / byte_rate; }
unsigned audio_millis() {
    if (cur < 0 || !byte_rate) return 0;
    unsigned int pb = played_bytes();
    return (pb / byte_rate) * 1000u + (pb % byte_rate) * 1000u / byte_rate;
}

void audio_pump() {
    if (!running) return;
    // The shell calls this after EVERY event, and a moving mouse sends hundreds of events a second. Reading the DMA chip is slow
    // (a real I/O port access, and an emulator has to stop to answer it), so do it at most 50 times a second: the 64 KB ring
    // holds about 370 ms of sound, so that is plenty. (Before this, moving the mouse while music played could make the mouse stall.)
    static unsigned int last_t = 0;
    if (ticks - last_t < 2) return;
    last_t = ticks;
    unsigned int p = dma_pos();
    consumed += (p - last_pos + RING_SIZE) % RING_SIZE;
    last_pos = p;
    if (base_bytes + consumed >= data_len) { audio_stop(); return; }   // the real audio has all been played: song over
    unsigned int free_bytes = RING_SIZE - (written - consumed);
    free_bytes &= ~511u;
    if (free_bytes >= 4096) fill_ring(free_bytes - 512);     // keep a little distance from the play position
    if (use_hda) hda_feed(written);
}

// ================= spectrum for the visualizer =================
// 16 bands, each measured with a Goertzel filter (a cheap way to ask "how much of frequency f is in these samples?")
static const short cos_tab[1024] = {
#include "gfx_audio_cos.inc"
};
static const unsigned short band_hz[16] = { 90, 130, 180, 250, 340, 460, 620, 840, 1130, 1520, 2050, 2750, 3700, 5000, 6700, 9000 };

static unsigned int isqrt64(unsigned long long v) {
    unsigned long long r = 0, bit = 1ULL << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= r + bit) { v -= r + bit; r = (r >> 1) + bit; } else r >>= 1;
        bit >>= 2;
    }
    return (unsigned int)r;
}

void audio_levels(unsigned char* out) {
    for (int b = 0; b < 16; b++) out[b] = 0;
    if (!running || paused || a_rate == 0) return;
    const int N = 512;
    static short x[512];
    unsigned int p = dma_pos();
    unsigned int step = a_chans * 2;
    unsigned int start = (p + RING_SIZE - (unsigned)N * step) % RING_SIZE;
    for (int i = 0; i < N; i++) {
        unsigned int o = (start + (unsigned)i * step) % RING_SIZE;
        x[i] = (short)(ring[o] | (ring[o + 1] << 8));
    }
    for (int b = 0; b < 16; b++) {
        unsigned int hz = band_hz[b];
        if (hz * 2 > a_rate * 9 / 10) continue;                // above what this file can contain
        int ang = (int)(hz * 1024u / a_rate);   // angle step in table units (1024 = full turn)
        int coef = 2 * cos_tab[ang & 1023];                    // 2*cos(w) in Q14
        long long s1 = 0, s2 = 0;
        for (int i = 0; i < N; i++) {
            long long s0 = (x[i] >> 4) + ((coef * s1) >> 14) - s2;
            s2 = s1; s1 = s0;
        }
        long long cross = ((long long)coef * s1 >> 14) * s2;
        long long power = s1 * s1 + s2 * s2 - cross;
        if (power < 0) power = 0;
        unsigned int mag = isqrt64((unsigned long long)power);     // about (amplitude/16) * N / 2
        unsigned int lv = mag / 9000;                              // 0..~255 for a loud tone
        if (lv > 255) lv = 255;
        unsigned int boosted = isqrt64((unsigned long long)lv * 255 * 255) ;   // lift quiet bands (square-root curve)
        out[b] = (unsigned char)(boosted > 255 ? 255 : boosted);
    }
}
