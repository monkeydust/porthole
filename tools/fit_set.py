"""Composes chosen images for the Radar 360's round 360x360 screen.

Usage: python fit_set.py <set folder> <fit> <numbers>

  <set folder>/originals/   candidates (numbered as contact_sheet.py lists them)
  <fit>                     0 = whole image inside the circle, 1 = fills the screen
  <numbers>                 which candidates to keep, e.g. 1,3,5-9  (or "all")

Writes the fitted 360x360 JPEGs into <set folder> and credits.txt beside them.
A number may carry its own fit after a colon, e.g. 4:1 or 7:0.2.
"""
import json
import math
import sys
from pathlib import Path

from PIL import Image, ImageEnhance, ImageFilter, ImageOps

SIZE = 360
EXTENSIONS = {".jpg", ".jpeg", ".png", ".webp", ".gif"}


def compose(src, dest, fit):
    """Fits the image to the round screen over a blurred, darkened copy of itself."""
    with Image.open(src) as im:
        im = ImageOps.exif_transpose(im).convert("RGB")
        w, h = im.size
        fill, whole = SIZE / min(w, h), SIZE / math.hypot(w, h)
        scale = whole + (fill - whole) * fit
        nw, nh = max(1, round(w * scale)), max(1, round(h * scale))
        canvas = ImageOps.fit(im, (SIZE, SIZE), Image.BILINEAR).filter(ImageFilter.GaussianBlur(14))
        canvas = ImageEnhance.Brightness(canvas).enhance(0.4)
        canvas.paste(im.resize((nw, nh), Image.LANCZOS), ((SIZE - nw) // 2, (SIZE - nh) // 2))
        canvas.save(dest, "JPEG", quality=92, progressive=False)


def parse(spec, count, default_fit):
    """Turns "1,3:1,5-9" into {index: fit}."""
    if spec == "all":
        return {i: default_fit for i in range(1, count + 1)}
    chosen = {}
    for part in spec.split(","):
        part, _, own = part.partition(":")
        fit = float(own) if own else default_fit
        a, _, b = part.partition("-")
        for i in range(int(a), int(b or a) + 1):
            chosen[i] = fit
    return chosen


def main():
    folder, default_fit = Path(sys.argv[1]), float(sys.argv[2])
    originals = folder / "originals"
    files = sorted(f for f in originals.iterdir() if f.is_file() and f.suffix.lower() in EXTENSIONS)
    chosen = parse(sys.argv[3], len(files), default_fit)
    manifest_path = originals / "manifest.json"
    manifest = json.loads(manifest_path.read_text("utf-8")) if manifest_path.exists() else {}

    for old in folder.glob("*.jpg"):  # replace an earlier selection
        old.unlink()
    credits = []
    for i, fit in sorted(chosen.items()):
        if not 1 <= i <= len(files):
            continue
        src = files[i - 1]
        compose(src, folder / (src.stem + ".jpg"), fit)
        m = manifest.get(src.name, {})
        credits.append("%s\n  %s\n  Author: %s\n  Licence: %s\n" % (src.stem, m.get("page", ""), m.get("author", "unknown"), m.get("licence", "see page")))
    source = manifest.get("_source", "Images from Wikimedia Commons.")
    (folder / "credits.txt").write_text(source + "\n\n" + "\n".join(credits), "utf-8")
    print("%s: fitted %d images" % (folder.name, len(credits)))


if __name__ == "__main__":
    main()
