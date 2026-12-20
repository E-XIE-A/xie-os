# The data drive (`xie-drive.vhd`)

XIE keeps your files on a **FAT32** drive, the same format USB sticks use, stored in a "fixed VHD" file called `xie-drive.vhd`. In QEMU it is the extra IDE drive (`index=2`, on the secondary channel). Without it the apps still start, but nothing can be saved ("No data drive found").

## How it is made

- `python tools/xiedrive.py create xie-drive.vhd --size 256` makes an empty 256 MB drive.
- `python tools/xiedrive.py add xie-drive.vhd photo.jpg /Pictures` copies a file in (the folder is created if needed).
- `python tools/xiedrive.py ls xie-drive.vhd /Music` lists a folder.
- `python tools/pack_media.py` converts everything in the `media/` folder and puts it on the drive (it uses `xiedrive.py` as a library). Other files on the drive are left alone.

## Layout

```
/Music        .wav songs (+ library.txt with titles/artists)
/Videos       .xvd videos (+ library.txt)
/Pictures     .bmp / .jpg
/Documents    your text files (Notepad saves here by default)
/System/settings.txt   wallpaper, volume, ... one name=value per line
```

## Using it from Windows

1. Open **Disk Management** (right-click Start). **Action -> Attach VHD**, browse to `xie-drive.vhd`. (Double-clicking the file in Explorer also works.)
2. Copy files in or out like a normal drive.
3. **Eject / detach it before starting XIE**, otherwise both sides may write at once and corrupt it.

## Supported formats

| Kind | Format |
|---|---|
| Audio | 16-bit **WAV**. MP3, FLAC, OGG, M4A, AAC, WMA, Opus are converted to WAV by `pack_media.py` (needs ffmpeg) |
| Video | **`.xvd`** (an "XVID" container: JPEG frames + raw sound), made by `pack_media.py` from MP4, MKV, AVI, MOV, WebM, etc. Default 15 fps, 480x270. Smaller: `--fps 12 --vsize 400x226 --vq 6` |
| Pictures | **BMP** (8, 24, 32-bit) and **baseline JPEG**, up to 2048 x 1536. No PNG, no progressive JPEG |
| Text | Notepad edits files up to 64 KB |

Install ffmpeg once: `winget install ffmpeg` (Windows) or `sudo apt install ffmpeg` (WSL).

## Adding files

- **Music/videos:** put them in `media/` and run `python tools/pack_media.py`. Note: this rebuilds the media on the drive.
- **Pictures/documents:** attach the VHD in Windows and copy them in, or use `xiedrive.py add`.
- Inside XIE, the Files app can copy, move and delete too.

## Encryption
The drive can be encrypted in place with `driveenc on` (Terminal). See [drive-encryption.md](drive-encryption.md). An encrypted drive can't be opened in Windows (its partition type is changed on purpose); use `driveenc off` first if you want to copy files with `xiedrive.py` or Windows.
