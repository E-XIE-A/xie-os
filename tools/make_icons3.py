#!/usr/bin/env python3
"""Makes three more glossy Vista icons (Clock, Pictures, Task Manager) and writes gfx_vista2.cpp. Run: python tools/make_icons3.py"""
from PIL import Image, ImageDraw, ImageFilter
import math, os
S = 8                                              # supersampling
W = 48 * S

def base():
    return Image.new("RGBA", (W, W), (0, 0, 0, 0))

def rr(d, box, r, fill, outline=None, width=0):
    d.rounded_rectangle([v * S for v in box], r * S, fill=fill, outline=outline, width=width * S)

def gloss(img, box, r):
    g = Image.new("RGBA", (W, W), (0, 0, 0, 0)); d = ImageDraw.Draw(g)
    x0, y0, x1, y1 = [v * S for v in box]
    d.rounded_rectangle([x0, y0, x1, (y0 + y1) // 2], r * S, fill=(255, 255, 255, 70))
    img.alpha_composite(g)

def shadow(img, box, r):
    sh = Image.new("RGBA", (W, W), (0, 0, 0, 0)); d = ImageDraw.Draw(sh)
    x0, y0, x1, y1 = [v * S for v in box]
    d.rounded_rectangle([x0 + 2 * S, y0 + 3 * S, x1 + 2 * S, y1 + 3 * S], r * S, fill=(0, 0, 0, 110))
    sh = sh.filter(ImageFilter.GaussianBlur(2 * S))
    img.alpha_composite(sh)

def clock():
    im = base(); shadow(im, (5, 5, 43, 43), 19)
    d = ImageDraw.Draw(im)
    d.ellipse([4 * S, 4 * S, 44 * S, 44 * S], fill=(70, 90, 120, 255))
    d.ellipse([6 * S, 6 * S, 42 * S, 42 * S], fill=(238, 244, 252, 255))
    d.ellipse([8 * S, 8 * S, 40 * S, 40 * S], fill=(252, 253, 255, 255), outline=(170, 185, 205, 255), width=S)
    for i in range(12):
        a = i * math.pi / 6
        r0, r1 = (15, 18.5) if i % 3 == 0 else (17, 18.5)
        d.line([(24 + r0 * math.sin(a)) * S, (24 - r0 * math.cos(a)) * S, (24 + r1 * math.sin(a)) * S, (24 - r1 * math.cos(a)) * S], fill=(40, 55, 80, 255), width=int((1.6 if i % 3 == 0 else 1) * S))
    def hand(angle, length, wid, col):
        a = math.radians(angle)
        d.line([24 * S, 24 * S, (24 + length * math.sin(a)) * S, (24 - length * math.cos(a)) * S], fill=col, width=int(wid * S))
    hand(300, 9, 2.6, (30, 45, 70, 255)); hand(60, 14, 1.8, (30, 45, 70, 255)); hand(170, 15, 1, (210, 50, 40, 255))
    d.ellipse([22 * S, 22 * S, 26 * S, 26 * S], fill=(210, 50, 40, 255))
    g = Image.new("RGBA", (W, W), (0, 0, 0, 0)); gd = ImageDraw.Draw(g)
    gd.ellipse([9 * S, 7 * S, 39 * S, 26 * S], fill=(255, 255, 255, 55)); im.alpha_composite(g)
    return im

def pictures():
    im = base(); shadow(im, (4, 8, 44, 40), 3)
    d = ImageDraw.Draw(im)
    rr(d, (4, 7, 44, 39), 3, (236, 240, 246, 255), (110, 124, 145, 255), 1)
    rr(d, (7, 10, 41, 36), 1.5, (120, 190, 245, 255))
    sky = Image.new("RGBA", (W, W), (0, 0, 0, 0)); sd = ImageDraw.Draw(sky)
    for y in range(10 * S, 36 * S):
        t = (y - 10 * S) / (26 * S)
        sd.line([7 * S, y, 41 * S, y], fill=(int(90 + 120 * t), int(170 + 70 * t), 245, 255))
    mask = Image.new("L", (W, W), 0); ImageDraw.Draw(mask).rounded_rectangle([7 * S, 10 * S, 41 * S, 36 * S], 1.5 * S, fill=255)
    im.paste(sky, (0, 0), mask)
    d = ImageDraw.Draw(im)
    d.ellipse([31 * S, 13 * S, 37 * S, 19 * S], fill=(255, 224, 90, 255))
    lay = Image.new("RGBA", (W, W), (0, 0, 0, 0)); ld = ImageDraw.Draw(lay)
    ld.polygon([(7 * S, 36 * S), (16 * S, 21 * S), (23 * S, 31 * S), (29 * S, 24 * S), (41 * S, 36 * S)], fill=(70, 150, 80, 255))
    ld.polygon([(7 * S, 36 * S), (12 * S, 29 * S), (20 * S, 36 * S)], fill=(50, 120, 65, 255))
    im.paste(lay, (0, 0), Image.composite(lay.split()[3], Image.new("L", (W, W), 0), mask))
    gloss(im, (4, 7, 44, 39), 3)
    return im

def taskmgr():
    im = base(); shadow(im, (4, 6, 44, 40), 4)
    d = ImageDraw.Draw(im)
    rr(d, (4, 6, 44, 40), 4, (60, 70, 88, 255), (30, 38, 52, 255), 1)
    rr(d, (7, 12, 41, 37), 2, (12, 26, 22, 255))
    for i in range(1, 5):
        d.line([(7 + i * 34 / 5) * S, 12 * S, (7 + i * 34 / 5) * S, 37 * S], fill=(30, 80, 55, 255), width=S // 2)
    for j in range(1, 4):
        d.line([7 * S, (12 + j * 25 / 4) * S, 41 * S, (12 + j * 25 / 4) * S], fill=(30, 80, 55, 255), width=S // 2)
    pts = [(8, 33), (13, 30), (17, 32), (22, 22), (27, 26), (32, 17), (36, 20), (40, 15)]
    d.line([(x * S, y * S) for x, y in pts], fill=(90, 255, 140, 255), width=int(1.8 * S), joint="curve")
    d.ellipse([5.5 * S, 8 * S, 7.5 * S, 10 * S], fill=(230, 80, 70, 255)); d.ellipse([9 * S, 8 * S, 11 * S, 10 * S], fill=(240, 200, 70, 255)); d.ellipse([12.5 * S, 8 * S, 14.5 * S, 10 * S], fill=(90, 210, 110, 255))
    gloss(im, (4, 6, 44, 40), 4)
    return im

def helpicon():
    im = base(); shadow(im, (5, 5, 43, 43), 19)
    d = ImageDraw.Draw(im)
    d.ellipse([4 * S, 4 * S, 44 * S, 44 * S], fill=(24, 84, 170, 255))
    d.ellipse([6 * S, 6 * S, 42 * S, 42 * S], fill=(58, 140, 230, 255))
    g = Image.new("RGBA", (W, W), (0, 0, 0, 0)); gd = ImageDraw.Draw(g)
    gd.ellipse([8 * S, 7 * S, 40 * S, 27 * S], fill=(255, 255, 255, 60)); im.alpha_composite(g)
    d = ImageDraw.Draw(im)
    d.arc([16 * S, 11 * S, 32 * S, 27 * S], 180, 400, fill=(255, 255, 255, 255), width=int(4.4 * S))
    d.line([(31 * S, 21 * S), (24 * S, 28 * S), (24 * S, 31 * S)], fill=(255, 255, 255, 255), width=int(4.4 * S), joint="curve")
    d.ellipse([21.6 * S, 34 * S, 27.6 * S, 40 * S], fill=(255, 255, 255, 255))
    return im

def pal_of(img48):
    q = img48.quantize(colors=250, method=Image.FASTOCTREE, dither=Image.NONE)
    pal = q.getpalette("RGBA")
    px = list(q.getdata())
    return pal, px

def encode(im):
    a48 = im.resize((48, 48), Image.LANCZOS)
    a16 = im.resize((16, 16), Image.LANCZOS)
    both = Image.new("RGBA", (48, 64), (0, 0, 0, 0)); both.paste(a48, (0, 0)); both.paste(a16, (0, 48))
    q = both.quantize(colors=250, method=Image.FASTOCTREE, dither=Image.NONE)
    pal = q.getpalette("RGBA")
    data = list(q.getdata())
    entries = [0x00000000]
    remap = {}
    n = len(pal) // 4
    for i in range(n):
        r, g, b, a = pal[i * 4:i * 4 + 4]
        remap[i] = len(entries); entries.append((a << 24) | (r << 16) | (g << 8) | b)
    while len(entries) < 256: entries.append(0)
    out48 = [0] * (48 * 48); out16 = [0] * 256
    for y in range(48):
        for x in range(48):
            i = data[y * 48 + x]; out48[y * 48 + x] = remap[i] if entries[remap[i]] >> 24 > 8 else 0
    for y in range(16):
        for x in range(16):
            i = data[(48 + y) * 48 + x] if False else q.getpixel((x, 48 + y)); out16[y * 16 + x] = remap[i] if entries[remap[i]] >> 24 > 8 else 0
    return entries, out48, out16

def emit(name, im, f):
    pal, p48, p16 = encode(im)
    f.write("const unsigned int vi_%s_pal[256] = {\n" % name)
    for i in range(0, 256, 8): f.write("  " + ",".join("0x%08X" % v for v in pal[i:i + 8]) + ",\n")
    f.write("};\nconst unsigned char vi_%s_p48[48*48] = {\n" % name)
    for i in range(0, 2304, 48): f.write("  " + ",".join(str(v) for v in p48[i:i + 48]) + ",\n")
    f.write("};\nconst unsigned char vi_%s_p16[16*16] = {\n" % name)
    for i in range(0, 256, 16): f.write("  " + ",".join(str(v) for v in p16[i:i + 16]) + ",\n")
    f.write("};\nconst VIcon vicon_%s = { vi_%s_pal, vi_%s_p48, vi_%s_p16 };\n\n" % (name, name, name, name))

here = os.path.dirname(os.path.abspath(__file__))
out = os.path.join(here, "..", "gfx_vista2.cpp")
with open(out, "w") as f:
    f.write("// GENERATED by tools/make_icons3.py. Do not edit by hand.\n#include \"gfx_vista.h\"\n\n")
    for n, fn in (("clock", clock), ("pictures", pictures), ("taskmgr", taskmgr), ("help", helpicon)):
        emit(n, fn(), f)
    # a preview sheet to look at
sheet = Image.new("RGBA", (48 * 3 * 4, 48 * 4), (30, 60, 100, 255))
for i, fn in enumerate((clock, pictures, taskmgr)):
    sheet.alpha_composite(fn().resize((192, 192), Image.LANCZOS), (i * 192, 0))
sheet.save("/tmp/icons3.png")
print("wrote", out)
