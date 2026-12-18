"""Previews fitted pictures as they will look on the round screen.

Usage: python round_sheet.py <folder of 360x360 JPEGs> <output .jpg>

Prints each picture's number and name, and saves a numbered sheet with the
corners masked off, so anything that loses its subject to the circle shows.
"""
import sys
from pathlib import Path

from PIL import Image, ImageDraw

COLS, CELL = 8, 184


def main():
    files = sorted(Path(sys.argv[1]).glob("*.jpg"))
    sheet = Image.new("RGB", (COLS * CELL, ((len(files) + COLS - 1) // COLS) * CELL), (60, 60, 60))
    mask = Image.new("L", (360, 360), 0)
    ImageDraw.Draw(mask).ellipse([0, 0, 359, 359], fill=255)
    draw = ImageDraw.Draw(sheet)
    for i, f in enumerate(files):
        im = Image.open(f).convert("RGB").resize((360, 360))
        rounded = Image.new("RGB", (360, 360), (60, 60, 60))
        rounded.paste(im, (0, 0), mask)
        x, y = (i % COLS) * CELL + 2, (i // COLS) * CELL + 2
        sheet.paste(rounded.resize((180, 180), Image.LANCZOS), (x, y))
        draw.text((x + 2, y + 1), str(i + 1), fill=(255, 255, 0))
        print(i + 1, f.name)
    sheet.save(sys.argv[2], quality=85)


if __name__ == "__main__":
    main()
