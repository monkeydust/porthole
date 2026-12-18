"""Makes a numbered contact sheet of the images in a folder.

Usage: python contact_sheet.py <folder> <output.jpg> [columns]
"""
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageOps

EXTENSIONS = {".jpg", ".jpeg", ".png", ".webp", ".gif"}


def main():
    src, out = Path(sys.argv[1]), sys.argv[2]
    cols = int(sys.argv[3]) if len(sys.argv) > 3 else 10
    cell = 150
    files = sorted(f for f in src.iterdir() if f.is_file() and f.suffix.lower() in EXTENSIONS)
    sheet = Image.new("RGB", (cols * cell, max(1, (len(files) + cols - 1) // cols) * cell), (20, 20, 20))
    draw = ImageDraw.Draw(sheet)
    for i, f in enumerate(files):
        try:
            im = ImageOps.fit(ImageOps.exif_transpose(Image.open(f)).convert("RGB"), (cell - 4, cell - 4))
        except (OSError, ValueError):
            continue
        x, y = (i % cols) * cell + 2, (i // cols) * cell + 2
        sheet.paste(im, (x, y))
        draw.rectangle([x, y, x + 24, y + 13], fill=(0, 0, 0))
        draw.text((x + 3, y + 1), str(i + 1), fill=(255, 255, 0))
        print(i + 1, f.name)
    sheet.save(out, quality=82)


if __name__ == "__main__":
    main()
