"""Saves what the device's screen shows: python screen_grab.py <device> <out.png>"""
import sys
import urllib.request

from PIL import Image, ImageDraw

raw = urllib.request.urlopen("http://%s/screen" % sys.argv[1], timeout=20).read()
assert len(raw) == 360 * 360 * 2, len(raw)
im = Image.new("RGB", (360, 360))
px = im.load()
for i in range(360 * 360):
    v = (raw[2 * i] << 8) | raw[2 * i + 1]
    px[i % 360, i // 360] = ((v >> 11) * 255 // 31, ((v >> 5) & 63) * 255 // 63, (v & 31) * 255 // 31)
mask = Image.new("L", (360, 360), 0)
ImageDraw.Draw(mask).ellipse((0, 0, 359, 359), fill=255)
out = Image.new("RGB", (360, 360), (60, 60, 60))
out.paste(im, (0, 0), mask)
out.save(sys.argv[2])
