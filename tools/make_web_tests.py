#!/usr/bin/env python3
"""Makes the generated test files of the Web browser in media/Documents/www/:
     img/gradient.bmp   img/rings.jpg   img/huge.jpg     (small pictures, one picture that is over the size limit)
     hostile.html                                          (a page built to hurt a careless browser)
The hand-written pages (index.html, typography.html ...) are plain files you can edit. Run:  python3 tools/make_web_tests.py
Then rebuild the drive:  python3 tools/pack_media.py --out /tmp/test-drive.vhd
"""
import os, math
from PIL import Image, ImageDraw

W = os.path.join("media", "Documents", "www")
os.makedirs(os.path.join(W, "img"), exist_ok=True)

# 160x100 24-bit BMP with a colour gradient
im = Image.new("RGB", (160, 100))
for y in range(100):
    for x in range(160):
        im.putpixel((x, y), (int(255 * x / 159), int(255 * y / 99), 160))
ImageDraw.Draw(im).rectangle([0, 0, 159, 99], outline=(0, 0, 0))
im.save(os.path.join(W, "img", "gradient.bmp"))

# 240x150 baseline JPEG: concentric rings
im = Image.new("RGB", (240, 150), (250, 250, 240))
d = ImageDraw.Draw(im)
for i in range(7):
    r = 70 - i * 10
    d.ellipse([120 - r, 75 - r, 120 + r, 75 + r], fill=(30 + i * 30, 90 + i * 20, 200 - i * 25))
im.save(os.path.join(W, "img", "rings.jpg"), quality=85, progressive=False)

# 2000x1500 JPEG (3 million pixels): over the 1 million pixel limit, must be refused
Image.new("RGB", (2000, 1500), (40, 120, 200)).save(os.path.join(W, "img", "huge.jpg"), quality=50, progressive=False)

# ---- the hostile page ----
parts = []
a = parts.append
a("<html><head><title>Hostile page</title><style>body{background-color:#fff0f0} .x{color:#a00}</style></head><body>\n")
a("<h1>Hostile page</h1>\n<p>This page tries to hurt a careless browser. If you can read this, the first part worked. "
  "Click the padlock to see which limits were hit.</p>\n")
a("<h3>1. 1200 nested divs</h3>\n")
a("<div>" * 1200)
a("<p class=x>Text inside 1200 nested divs (the nesting limit is 48, so this is flattened).</p>\n")
a("</div>" * 1200)
a("<h3>2. A 300 KB attribute value</h3>\n")
a('<p title="' + "A" * 300000 + '" class="x">The attribute above is cut at 1000 characters.</p>\n')
a("<h3>3. A 10 000 character word with no spaces</h3>\n<p>" + "W" * 10000 + "</p>\n")
a("<h3>4. 10000 entities</h3>\n<p>" + "&amp;&lt;&#65;&#x42;&bogus;&#99999999999;" * 1700 + "</p>\n")
a("<h3>5. 2500 tags that are never closed</h3>\n")
a("<b><i><u><span>x" * 500)
a("\n<h3>6. Lots of unclosed paragraphs and list items</h3>\n")
a("<p>para" * 250 + "<ul>" + "<li>item" * 250)
a("\n<h3>7. A table with 8 rows and 40 columns (nothing closed)</h3>\n<table border=1>")
a("".join("<tr>" + "<td>c" * 40 for _ in range(8)))
a("</table>\n")
a("<h3>8. Unterminated everything (you will not see anything after this line)</h3>\n")
a("<a href=\"javascript:alert(1)\" onclick=\"alert(1)\">bad link</a> <a href='https://example.com/")
a("<!-- an unterminated comment <script>alert(1)</script> ")
a("<style> p { color: red ")
a("<script> while(true){}")
a("<div class='x' title=\"never closed ")
open(os.path.join(W, "hostile.html"), "w", encoding="latin-1").write("".join(parts))
print("hostile.html: %d bytes" % os.path.getsize(os.path.join(W, "hostile.html")))

# a second page that goes over the element limit (6000) and the item limit
with open(os.path.join(W, "hostile-limit.html"), "w") as f:
    f.write("<html><head><title>Element limit</title></head><body><h1>Element limit</h1><p>Eight thousand elements follow. Only the first 6000 are kept.</p>")
    f.write("<span>x</span> " * 8000)
    f.write("<p>This text is after the limit and is never shown.</p></body></html>")
