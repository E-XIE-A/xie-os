#!/usr/bin/env python3
"""Makes 9 short demo songs (synthesised, no copyright) plus media/library.txt, so the Media Player has a library.
Needs numpy:  pip install numpy      Then run:  python tools/pack_media.py"""
import os, wave
import numpy as np

os.makedirs("media", exist_ok=True)
rng = np.random.default_rng(7)

def midi(n): return 440.0 * 2 ** ((n - 69) / 12)

def note(freq, dur, rate, kind="saw", vol=0.3):
    t = np.arange(int(rate * dur)) / rate
    ph = (freq * t) % 1.0
    if kind == "saw":    w = 2 * ph - 1
    elif kind == "sq":   w = np.where(ph < 0.5, 1.0, -1.0)
    elif kind == "tri":  w = 4 * np.abs(ph - 0.5) - 1
    else:                w = np.sin(2 * np.pi * freq * t)
    env = np.minimum(1, t / 0.01) * np.exp(-3.0 * t / max(dur, 0.05)) * np.minimum(1, (dur - t) / 0.03)
    return w * env * vol

def kick(rate):
    t = np.arange(int(rate * 0.18)) / rate
    return np.sin(2 * np.pi * (140 * t - 600 * t * t * 0.5 + 40 * t)) * np.exp(-18 * t) * 0.8

def hat(rate):
    t = np.arange(int(rate * 0.04)) / rate
    return rng.standard_normal(len(t)) * np.exp(-90 * t) * 0.18

def snare(rate):
    t = np.arange(int(rate * 0.14)) / rate
    return (rng.standard_normal(len(t)) * 0.5 + np.sin(2 * np.pi * 190 * t) * 0.4) * np.exp(-22 * t) * 0.5

def song(path, rate, bpm, root, scale, bars, lead, bass, drums, seed, stereo=True):
    r = np.random.default_rng(seed)
    beat = 60.0 / bpm
    n = int(rate * beat * 4 * bars)
    L = np.zeros(n + rate); R = np.zeros(n + rate)
    def put(buf, sig, at):
        a = int(at * rate); buf[a:a + len(sig)] += sig[:len(buf) - a]
    sc = [root + s for s in scale]
    chord_roots = [0, 3, 4, 2] if seed % 2 else [0, 5, 3, 4]
    for bar in range(bars):
        cr = chord_roots[bar % 4]
        t0 = bar * 4 * beat
        for b in range(8):                                    # bass: eighth notes
            deg = (cr if b % 4 != 3 else cr + 2) % len(sc)
            f = midi(sc[deg] - 24)
            s = note(f, beat * 0.45, rate, bass, 0.32)
            put(L, s, t0 + b * beat / 2); put(R, s, t0 + b * beat / 2)
        for k in range(16):                                   # lead: sixteenth-note melody with rests
            if r.random() < 0.38: continue
            deg = (cr + int(r.integers(0, 5))) % len(sc)
            f = midi(sc[deg] + 12 + (12 if r.random() < 0.25 else 0))
            s = note(f, beat * 0.5, rate, lead, 0.16)
            pan = 0.35 + 0.3 * r.random()
            put(L, s * (1 - pan), t0 + k * beat / 4); put(R, s * pan * 1.4, t0 + k * beat / 4)
        if drums:
            for b in range(4):
                if b % 2 == 0: put(L, kick(rate), t0 + b * beat); put(R, kick(rate), t0 + b * beat)
                else:          put(L, snare(rate), t0 + b * beat); put(R, snare(rate), t0 + b * beat)
            for h in range(8):
                put(L, hat(rate), t0 + h * beat / 2 + beat / 4); put(R, hat(rate), t0 + h * beat / 2 + beat / 4)
    L, R = L[:n], R[:n]
    fade = np.minimum(1, np.arange(n) / (rate * 0.05)) * np.minimum(1, (n - np.arange(n)) / (rate * 1.0))
    L *= fade; R *= fade
    peak = max(np.abs(L).max(), np.abs(R).max(), 1e-6)
    L = L / peak * 0.8; R = R / peak * 0.8
    data = np.stack([L, R], axis=1) if stereo else ((L + R) / 2)[:, None]
    pcm = (data * 32767).astype("<i2")
    with wave.open(path, "wb") as w:
        w.setnchannels(2 if stereo else 1); w.setsampwidth(2); w.setframerate(rate); w.writeframes(pcm.tobytes())

MAJ = [0, 2, 4, 5, 7, 9, 11]; MIN = [0, 2, 3, 5, 7, 8, 10]; PEN = [0, 2, 4, 7, 9]
tracks = [  # file, title, artist, album, year, stars, playlists, rate, bpm, root, scale, bars, lead, bass, drums, seed, stereo
 ("Mesozoic Groove", "Mesozoic Beat", "Dino Disco", 5, "1,3", 44100, 118, 57, MIN, 8, "saw", "sq", True, 1, True),
 ("Tail Wag",        "Mesozoic Beat", "Dino Disco", 4, "3",   22050, 126, 62, MAJ, 8, "sq",  "tri", True, 2, True),
 ("Amber Lights",    "Mesozoic Beat", "Dino Disco", 5, "2,3", 22050,  96, 60, PEN, 6, "tri", "sin", False, 3, True),
 ("Fossil Funk",     "Mesozoic Beat", "Dino Disco", 3, "3",   22050, 108, 55, MIN, 8, "saw", "tri", True, 4, True),
 ("Neon Tide",       "The Static",    "Neon Tide",  4, "2,3", 22050, 124, 64, MIN, 8, "sq",  "sq",  True, 5, True),
 ("Night Compile",   "Null Pointers", "Night Compile", 5, "1,2", 22050, 100, 52, MIN, 8, "tri", "tri", True, 6, True),
 ("Paper Moons",     "Lena Voss",     "Paper Moons", 4, "2",  22050,  84, 65, MAJ, 6, "sin", "sin", False, 7, True),
 ("Glass Garden",    "Aero",          "Glass Garden", 3, "1,2", 22050, 92, 59, PEN, 6, "sin", "tri", False, 8, True),
 ("Low Battery",     "The Idle Loop", "Low Battery", 4, "1",  22050,  76, 50, MIN, 6, "sq",  "tri", True, 9, True),
]
lines = ["#playlists: Coding music, Late night, Road trip"]
for title, artist, album, stars, pl, rate, bpm, root, scale, bars, lead, bass, drums, seed, st in tracks:
    fn = title + ".wav"
    print("making", fn)
    song(os.path.join("media", fn), rate, bpm, root, scale, bars, lead, bass, drums, seed, st)
    lines.append("%s | %s | %s | %s | 2026 | %d | %s" % (fn, title, artist, album, stars, pl))
# ---- a short demo video (needs ffmpeg + Pillow): a pixel dino running past cacti, with a tune ----
import shutil, subprocess
if shutil.which("ffmpeg"):
    from PIL import Image, ImageDraw
    DINO = ["....................##########....", "...................############...", "...................###.########...", "...................############...",
            "...................############...", "...................######.......", "..#.................#########.....", "..##...............########.......",
            "..###............###########.....", "..####..........##############....", "..#####........###############.....", "...######.....################.....",
            "....#########################.....", ".....########################.....", "......######################......", ".......###################.......",
            "........##############.....##.....", ".........#####...####...........", ".........####.....###...........", ".........###......###..........."]
    W, H, FPS, SECS = 960, 540, 15, 10
    song("media/_demo_video_audio.wav", 22050, 112, 57, MIN, 5, "saw", "sq", True, 11, True)
    os.makedirs("media/_frames", exist_ok=True)
    for f in range(FPS * SECS):
        t = f / FPS
        im = Image.new("RGB", (W, H)); d = ImageDraw.Draw(im)
        for y in range(H - 120):                                   # sky gradient
            c = int(40 + 150 * y / (H - 120)); d.line([(0, y), (W, y)], fill=(c // 2, c, 255 - c // 3))
        d.ellipse((760, 50, 860, 150), fill=(255, 240, 150))        # sun
        for k in range(4):                                         # clouds
            cx = int((k * 330 - t * 40) % (W + 200)) - 100
            d.ellipse((cx, 90 + k * 25, cx + 150, 140 + k * 25), fill=(245, 250, 255)); d.ellipse((cx + 40, 70 + k * 25, cx + 150, 130 + k * 25), fill=(245, 250, 255))
        d.rectangle((0, H - 120, W, H), fill=(110, 190, 90)); d.rectangle((0, H - 120, W, H - 108), fill=(70, 150, 60))
        for k in range(8):                                         # ground stripes scroll
            gx = int((k * 140 - t * 420) % (W + 140)) - 70; d.rectangle((gx, H - 70, gx + 70, H - 62), fill=(90, 165, 75))
        for k in range(3):                                         # cacti scroll
            cx = int((k * 420 + 700 - t * 420) % (W + 420)) - 100
            d.rectangle((cx, H - 190, cx + 26, H - 108), fill=(30, 110, 50)); d.rectangle((cx - 22, H - 160, cx - 6, H - 140), fill=(30, 110, 50)); d.rectangle((cx + 32, H - 175, cx + 48, H - 150), fill=(30, 110, 50))
        bob = int(abs(__import__("math").sin(t * 9)) * 26)
        for ry, row in enumerate(DINO):
            for rx, ch in enumerate(row):
                if ch == "#":
                    x0, y0 = 150 + rx * 8, H - 108 - 160 + ry * 8 - bob
                    d.rectangle((x0, y0, x0 + 7, y0 + 7), fill=(60, 200, 70))
        d.rectangle((150 + 28 * 8, H - 108 - 160 + 2 * 8 - bob, 150 + 28 * 8 + 7, H - 108 - 160 + 3 * 8 - bob + 7), fill=(10, 10, 10))
        d.text((24, 20), "XIE MEDIA PLAYER  -  demo video", fill=(255, 255, 255))
        im.save("media/_frames/f%04d.png" % f)
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-framerate", str(FPS), "-i", "media/_frames/f%04d.png", "-i", "media/_demo_video_audio.wav",
                    "-c:v", "libx264", "-pix_fmt", "yuv420p", "-c:a", "aac", "-shortest", "media/Dino Run.mp4"], check=True)
    shutil.rmtree("media/_frames"); os.remove("media/_demo_video_audio.wav")
    lines.append("Dino Run.mp4 | Dino Run | Dino Studios | Demo Shorts | 2026 | 5 |")
    # and one mp3, to show that other music formats are converted automatically
    r = subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", "media/Neon Tide.wav", "-codec:a", "libmp3lame", "-b:a", "128k", "-metadata", "title=Neon Tide (MP3)", "media/Neon Tide.mp3"])
    if r.returncode == 0:
        lines.append("Neon Tide.mp3 | Neon Tide (MP3) | The Static | Neon Tide | 2026 | 4 | 2,3")
open("media/library.txt", "w", encoding="utf-8").write("\n".join(lines) + "\n")
print("done. Now run: python tools/pack_media.py")
