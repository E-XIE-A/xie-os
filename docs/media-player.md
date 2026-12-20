# XIE Media Player

> **Note:** parts of this page describe an older setup (a separate `media.img` disk). Music and videos now live on the FAT32 data drive `xie-drive.vhd`; see [drive.md](drive.md). The keys and memory notes are still right.

The Media Player plays music and videos from a third disk, `media.img`. It looks like the Windows Vista-era player.

![Library](../screenshots/vista-media-player.png)
![Video](../screenshots/vista-media-video.png)

## Using it
Start menu -> **Media Player** (or the desktop icon). Click a song or video to play it.

| What | How |
|---|---|
| Play / pause | big round button, or Space |
| Next / previous | the two buttons next to play, or `N` / `P` |
| Stop | square button, or `S` |
| Shuffle / repeat | the first two round buttons, or `H` / `R` |
| Jump inside a song | click or drag the blue bar |
| Volume | click or drag the slider, or Left / Right arrows |
| Jump 10 seconds in a video | Left / Right arrows |
| Leave a video (it keeps playing) | Esc, or the Videos tab |
| Search | click the box (or `/`) and type; Esc clears it |
| Sort | click Title / Length / Artist / Album, or Songs / Artist / Album on the left |
| Playlists | the three names on the left (they come from `media/library.txt`) |

## Putting your own music and movies on the disk
1. Copy files into `C:\XIE\media`. Music: `.wav .mp3 .flac .ogg .m4a .aac .wma .opus`. Videos: `.mp4 .mkv .avi .mov .webm .wmv .m4v .mpg .flv`.
2. Install ffmpeg once (needed for everything except plain 16-bit `.wav`): Windows `winget install ffmpeg`, WSL `sudo apt install ffmpeg`.
3. Run `python tools/pack_media.py` in the XIE folder. It converts everything and writes `media.img`.
4. Start QEMU with `.\run.ps1` (it adds the media disk and the sound card automatically).

Optional `media/library.txt` sets titles, artists, albums, years, star ratings and playlists:
```
#playlists: Coding music, Late night, Road trip
My Song.mp3 | My Song | Some Band | Some Album | 2024 | 5 | 1,3
```
Without it, XIE uses the tags inside the files (or the file name).

Smaller or smoother videos: `python tools/pack_media.py --fps 12 --vsize 400x226 --vq 6`. Defaults: 15 fps, 480x270, quality 5. The disk holds up to 60 items.

## How it works (for the curious)
- **Sound card:** a Sound Blaster 16 (`-device sb16`). `gfx_audio.cpp` programs it through DMA: a 64 KB ring buffer in RAM at 0x200000 that the card plays in a loop, and the driver refills the part it has already played (`audio_pump`, about every 50 ms). There is no interrupt handler.
- **Media disk:** the third IDE drive. Sector 0 = header and playlist names, sectors 1-10 = a table of up to 60 items (84 bytes each, struct `MediaEntry`), then the files.
- **Video:** a video is stored as an `XVID` container: a header, a frame index, one JPEG picture per frame and one block of raw 16-bit sound. `gfx_jpeg.cpp` is a from-scratch baseline JPEG decoder (Huffman, dequantise, inverse DCT, YCbCr to RGB). The sound card's position is the clock: every 50 ms the player works out which picture belongs to the sound that is playing right now, decodes it and draws it, so picture and sound stay together (slow frames are skipped, never the sound).
- **Visualizer:** 16 Goertzel filters measure how much of 16 frequencies is in the last 512 samples that were played.
- **Memory map (high RAM):** DMA ring 0x200000, video picture 0x2A00000, preview picture 0x2B00000, compressed frame 0x2990000. Kernel code and variables stay below 0xA0000 (the VGA window).
