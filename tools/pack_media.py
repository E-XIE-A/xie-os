#!/usr/bin/env python3
"""Packs the music and videos in media/ into xie-drive.vhd, the XIE data drive (a FAT32 drive; the third drive in QEMU).
Windows can open the .vhd too (Disk Management > Action > Attach VHD) to copy files in and out.

    python tools/pack_media.py                  (run it inside the XIE folder)
    python tools/pack_media.py --fps 12 --vsize 400x226 --vq 6     (smaller videos)

What goes in media/:
  music   .wav .mp3 .flac .ogg .m4a .aac .wma .opus   (anything that is not a plain 16-bit .wav is converted with ffmpeg)
  videos  .mp4 .mkv .avi .mov .webm .wmv .m4v .mpg .flv   (converted with ffmpeg to small JPEG pictures + sound)
  library.txt (optional) describes the songs and videos. One line per file, fields separated by |
        #playlists: Coding music, Late night, Road trip
        File name.mp3 | Title | Artist | Album | Year | Stars (0-5) | playlist numbers, e.g. 1,3
  Files that are not listed use their tags (title, artist, album, year) or the file name.

ffmpeg is needed for everything except plain .wav files:
  Windows:  winget install ffmpeg            WSL/Ubuntu:  sudo apt install ffmpeg

On the drive: music goes to /Music as .wav files, videos to /Videos as .xvd files (an "XVID" container: header, frame index,
JPEG pictures, raw PCM sound - see gfx_video.cpp), and a library.txt in each folder holds the titles. Other files on the drive are untouched.
"""
import argparse, glob, json, os, shutil, struct, subprocess, sys, tempfile, wave

AUDIO_EXT = {".wav", ".mp3", ".flac", ".ogg", ".oga", ".m4a", ".aac", ".wma", ".opus"}
VIDEO_EXT = {".mp4", ".mkv", ".avi", ".mov", ".webm", ".wmv", ".m4v", ".mpg", ".mpeg", ".flv"}
MAXF, FIRST_FILE_SECTOR = 60, 11

ap = argparse.ArgumentParser()
ap.add_argument("--src", default="media")
ap.add_argument("--out", default="xie-drive.vhd")
ap.add_argument("--size", type=int, default=0, help="drive size in MB (default: big enough for the media + 64 MB)")
ap.add_argument("--append", action="store_true", help="add to an existing drive instead of making a new one")
ap.add_argument("--fps", type=int, default=15, help="video frames per second (default 15)")
ap.add_argument("--vsize", default="480x270", help="video size, at most 640x360 (default 480x270)")
ap.add_argument("--vq", type=int, default=5, help="JPEG quality 2 (best, big) .. 31 (worst, small); default 5")
ap.add_argument("--rate", type=int, default=44100, help="music sample rate when converting (default 44100)")
args = ap.parse_args()
VW, VH = (int(v) for v in args.vsize.lower().split("x"))
if VW > 640 or VH > 360 or VW % 2 or VH % 2:
    sys.exit("--vsize must be even numbers, at most 640x360")

FFMPEG, FFPROBE = shutil.which("ffmpeg"), shutil.which("ffprobe")

def cstr(s, n):
    return s.encode("latin-1", "replace")[:n - 1].ljust(n, b"\0")

def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(r.stderr.strip().splitlines()[-1] if r.stderr.strip() else "ffmpeg failed")
    return r.stdout

def tags_of(path):
    if not FFPROBE:
        return {}
    try:
        info = json.loads(run([FFPROBE, "-v", "quiet", "-print_format", "json", "-show_format", path]))
        return {k.lower(): v for k, v in info.get("format", {}).get("tags", {}).items()}
    except Exception:
        return {}

# ---- library.txt ----
meta, playlists, order = {}, [], []
lib = os.path.join(args.src, "library.txt")
if os.path.exists(lib):
    for line in open(lib, encoding="utf-8"):
        line = line.strip()
        if line.lower().startswith("#playlists:"):
            playlists = [p.strip() for p in line.split(":", 1)[1].split(",") if p.strip()][:4]
        elif line and not line.startswith("#"):
            f = [p.strip() for p in line.split("|")]
            meta[f[0].lower()] = f
            order.append(f[0])

on_disk = sorted(f for f in os.listdir(args.src) if os.path.splitext(f)[1].lower() in AUDIO_EXT | VIDEO_EXT)
listed = [f for f in order if f in on_disk]
files = (listed + [f for f in on_disk if f not in listed])[:MAXF]
if not files:
    sys.exit("No music or videos in %s/ - run: python tools/make_demo_media.py" % args.src)

tmp = tempfile.mkdtemp(prefix="xiepack")

# ---- converters: each returns the bytes to store on the disk plus (rate, channels, seconds) ----
def music_blob(path):
    ext = os.path.splitext(path)[1].lower()
    if ext == ".wav":
        try:
            with wave.open(path) as w:
                if w.getsampwidth() == 2 and w.getframerate() <= 44100 and w.getnchannels() in (1, 2):
                    return open(path, "rb").read(), w.getframerate(), w.getnchannels(), w.getnframes() // w.getframerate()
        except wave.Error:
            pass
    if not FFMPEG:
        raise RuntimeError("needs ffmpeg (see the top of this script)")
    out = os.path.join(tmp, "m.wav")
    run([FFMPEG, "-y", "-i", path, "-vn", "-ac", "2", "-ar", str(args.rate), "-c:a", "pcm_s16le", out])
    with wave.open(out) as w:
        return open(out, "rb").read(), w.getframerate(), w.getnchannels(), w.getnframes() // w.getframerate()

def video_blob(path):
    if not FFMPEG:
        raise RuntimeError("needs ffmpeg (see the top of this script)")
    fdir = os.path.join(tmp, "frames")
    shutil.rmtree(fdir, ignore_errors=True); os.makedirs(fdir)
    vf = "fps=%d,scale=%d:%d:force_original_aspect_ratio=decrease,pad=%d:%d:(ow-iw)/2:(oh-ih)/2:black" % (args.fps, VW, VH, VW, VH)
    run([FFMPEG, "-y", "-i", path, "-an", "-vf", vf, "-q:v", str(args.vq), "-pix_fmt", "yuvj420p", os.path.join(fdir, "f%06d.jpg")])
    frames = sorted(glob.glob(os.path.join(fdir, "f*.jpg")))
    if not frames:
        raise RuntimeError("no pictures could be read")
    rate, chans = 22050, 2
    araw = os.path.join(tmp, "a.raw")
    try:
        run([FFMPEG, "-y", "-i", path, "-vn", "-ac", str(chans), "-ar", str(rate), "-f", "s16le", araw])
        audio = open(araw, "rb").read()
    except RuntimeError:
        audio = b""
    secs = len(frames) / args.fps
    if len(audio) < 4:                                   # no sound track: play silence so the audio clock can drive the video
        audio = b"\0" * (int(secs * rate) * chans * 2)
    audio = audio[: len(audio) - len(audio) % 4]
    pics = [open(f, "rb").read() for f in frames]
    big = max(len(p) for p in pics)
    if big > 0x40000:
        raise RuntimeError("a picture is %d KB (limit 256 KB): use a smaller --vsize or a higher --vq" % (big // 1024))
    index_off = 512
    index_len = (len(pics) + 1) * 4
    data_off = index_off + (index_len + 511) // 512 * 512
    offs, pos = [], data_off
    for p in pics:
        offs.append(pos); pos += len(p)
    offs.append(pos)
    audio_off = (pos + 511) // 512 * 512
    header = struct.pack("<4sHHHHIIIIII", b"XVID", VW, VH, args.fps, 0, len(pics), audio_off, len(audio), rate, chans, index_off)
    blob = header.ljust(512, b"\0") + struct.pack("<%dI" % len(offs), *offs)
    blob = blob.ljust(data_off, b"\0") + b"".join(pics)
    blob = blob.ljust(audio_off, b"\0") + audio
    return blob, rate, chans, int(secs)

# ---- build ----
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import xiedrive
staged = {0: [], 1: []}                       # 0 = music, 1 = videos: (name on the drive, bytes, library.txt line)
nmusic = nvideo = 0
used_names = set()
for f in files:
    path = os.path.join(args.src, f)
    is_video = os.path.splitext(f)[1].lower() in VIDEO_EXT
    try:
        blob, rate, chans, secs = video_blob(path) if is_video else music_blob(path)
    except RuntimeError as e:
        print("skipped %s: %s" % (f, e)); continue
    m = meta.get(f.lower())
    if m is None:
        t = tags_of(path)
        m = [f, t.get("title") or os.path.splitext(f)[0], t.get("artist") or "Unknown artist", t.get("album") or ("Videos" if is_video else "Unknown album"),
             (t.get("date") or "0")[:4], "0", ""]
    m = m + [""] * (7 - len(m))
    stem = "".join(ch for ch in os.path.splitext(f)[0] if ch not in '\\/:*?"<>|')[:50].strip(" .") or "track"
    if not is_video and os.path.splitext(f)[1].lower() != ".wav":
        stem += " (from " + os.path.splitext(f)[1][1:].upper() + ")"          # converted music: say what it was
    name = stem + (".xvd" if is_video else ".wav")
    n = 2
    while (is_video, name.lower()) in used_names:
        name = "%s %d%s" % (stem, n, ".xvd" if is_video else ".wav"); n += 1
    used_names.add((is_video, name.lower()))
    line = " | ".join([name] + [x.replace("|", "/") for x in m[1:7]])
    staged[1 if is_video else 0].append((name, blob, line))
    nvideo += is_video; nmusic += (not is_video)
    print("  %-40s %s  %5.1f MB" % (f[:40], "video" if is_video else "music", len(blob) / 1048576))

total = sum(len(b) for k in staged for _, b, _ in staged[k])
for root_, _, fs_ in os.walk(args.src):
    if root_ != args.src:
        total += sum(os.path.getsize(os.path.join(root_, f_)) for f_ in fs_)
size_mb = args.size or max(128, int(total / 1048576 * 1.15) + 64)
if os.path.exists(args.out) and not args.append:
    os.remove(args.out)
if not os.path.exists(args.out):
    xiedrive.create(args.out, size_mb)
d = xiedrive.Drive(args.out)
for kind, folder in ((0, "/Music"), (1, "/Videos")):
    if not staged[kind]:
        continue
    d.mkdir(folder)
    text = ("#playlists: " + ", ".join(playlists) + "\n" if playlists else "") + "\n".join(l for _, _, l in staged[kind]) + "\n"
    old = d.find(d.mkdir(folder), "library.txt")
    if old:
        raise SystemExit("%s/library.txt is already on the drive; build a fresh drive (leave out --append)" % folder)
    for name, blob, _ in staged[kind]:
        d.put_file(folder, name, blob)
    d.put_file(folder, "library.txt", text.encode("utf-8"))
# extra folders: everything in media/Pictures and media/Documents is copied to /Pictures and /Documents (any other
# folder inside media/ is copied the same way: media/Anything -> /Anything, sub-folders included)
for sub in sorted(os.listdir(args.src)):
    full = os.path.join(args.src, sub)
    if not os.path.isdir(full):
        continue
    d.mkdir("/" + sub)
    # walk the folder including its sub-folders (media/Documents/www/img/x.bmp -> /Documents/www/img/x.bmp)
    for root_, dirs_, fs_ in os.walk(full):
        dirs_[:] = sorted(x for x in dirs_ if not x.startswith(".") and x != "__pycache__")
        rel = os.path.relpath(root_, args.src).replace(os.sep, "/")
        for f in sorted(fs_):
            if not f.startswith("."):
                d.put_file("/" + rel, f, os.path.join(root_, f))
d.close()
shutil.rmtree(tmp, ignore_errors=True)
print("wrote %s: %d songs, %d videos, %d playlists" % (args.out, nmusic, nvideo, len(playlists)))
