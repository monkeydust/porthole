"""Fetches the lead image of each famous Banksy work from its Wikipedia article
and fits it to the Radar 360's round 360x360 screen.

Usage: python fetch_banksy.py <destination folder>

  <destination>/originals/   the images as downloaded
  <destination>/*.jpg        360x360 versions, composed for the round screen
  <destination>/credits.txt  where each image came from
"""
import json
import math
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

from PIL import Image, ImageEnhance, ImageFilter, ImageOps

API = "https://en.wikipedia.org/w/api.php"
HEADERS = {"User-Agent": "PhotoFrameFetcher/1.0 (personal photo frame script)"}
SIZE = 360
# How far between "whole image inside the circle" (0) and "fills the screen" (1).
# Artworks keep nearly all of the picture; only the corners are trimmed.
FIT = 0.35

WORKS = [
    "Girl with Balloon", "Love is in the Bin", "Love Is in the Air (Banksy)", "Kissing Coppers",
    "Devolved Parliament", "Mobile Lovers", "Slave Labour (mural)", "One Nation Under CCTV",
    "Season's Greetings (Banksy)", "Game Changer (Banksy)", "Well Hung Lover", "The Mild Mild West",
    "Pulp Fiction (Banksy)", "Sweep It Under the Carpet", "Spy Booth", "Art Buff",
    "Girl with a Pierced Eardrum", "The Son of a Migrant from Syria", "Show Me the Monet",
    "Valentine's Day Mascara", "Aachoo!!", "Napalm (Banksy)", "Yellow Lines Flower Painter",
    "Space Girl and Bird", "Bomb Hugger", "Laugh Now", "Create Escape", "The Drinker",
    "Forgive Us Our Trespasses (Banksy)", "Nola (Banksy)", "Cardinal Sin (Banksy)", "Paint Pot Angel",
    "Mediterranean Sea View 2017", "Morning Is Broken", "Dismaland", "Better Out Than In",
    "Parachuting Rat", "Banksy rat", "Sirens of the Lambs", "Trolley Hunters", "Flying Balloon Girl",
    "Rage, the Flower Thrower", "Hula Hooping Girl", "Draw the Raised Bridge", "Gorilla in a Pink Mask",
    "Banging Your Head Against a Brick Wall", "Vandalised Oil (Choppers)", "Sunflowers from Petrol Station",
    "Keep It Spotless", "Simple Intelligence Testing", "Subject to Availability", "The Grin Reaper",
    "Nighthawks (Banksy)", "Turbo Zone Truck", "London animal series", "Royal Courts of Justice mural",
    "The Walled Off Hotel", "Exit Through the Gift Shop", "Wall and Piece", "Think Tank (Blur album)",
]


# Articles whose lead image is not a Banksy piece (redirects to other subjects, buildings, logos).
SKIP = {"Devolution", "Morning Is Broken", "The Walled Off Hotel", "Dismaland", "Banksy", "Wall and Piece",
        "Devolved Parliament", "Banksy tribute to Michael Caine", "Kissing Coppers", "Leake Street", "MoneyBart",
        "Paris (Paris Hilton album)", "The Antics Roadshow", "The Office Party"}


def fetch(url, timeout=60):
    """GET with patient retries when the server asks us to slow down."""
    for attempt in range(6):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=HEADERS), timeout=timeout) as r:
                return r.read()
        except urllib.error.HTTPError as e:
            if e.code not in (429, 503) or attempt == 5:
                raise
            time.sleep(min(int(e.headers.get("Retry-After") or 0) or 5 * (attempt + 1), 60))


def lead_images(titles):
    """Maps article title -> (image URL, article title after redirects)."""
    out = {}
    for i in range(0, len(titles), 40):
        q = urllib.parse.urlencode({"action": "query", "format": "json", "formatversion": "2", "redirects": "1",
                                    "prop": "pageimages", "piprop": "thumbnail", "pithumbsize": "500", "pilicense": "any",
                                    "titles": "|".join(titles[i:i + 40])})
        data = json.loads(fetch(API + "?" + q, 30))["query"]
        for page in data.get("pages", []):
            if page.get("thumbnail"):
                out[page["title"]] = page["thumbnail"]["source"]
        time.sleep(1)
    return out


def compose(src, dest):
    """Fits the image to the round screen over a blurred, darkened copy of itself."""
    with Image.open(src) as im:
        im = ImageOps.exif_transpose(im).convert("RGB")
        w, h = im.size
        fill, whole = SIZE / min(w, h), SIZE / math.hypot(w, h)
        scale = whole + (fill - whole) * FIT
        nw, nh = max(1, round(w * scale)), max(1, round(h * scale))
        canvas = ImageOps.fit(im, (SIZE, SIZE), Image.BILINEAR).filter(ImageFilter.GaussianBlur(14))
        canvas = ImageEnhance.Brightness(canvas).enhance(0.4)
        canvas.paste(im.resize((nw, nh), Image.LANCZOS), ((SIZE - nw) // 2, (SIZE - nh) // 2))
        canvas.save(dest, "JPEG", quality=92, progressive=False)


def main():
    dest = Path(sys.argv[1])
    originals = dest / "originals"
    originals.mkdir(parents=True, exist_ok=True)

    # Wikipedia's own list of articles about individual works, plus the names above.
    q = urllib.parse.urlencode({"action": "query", "format": "json", "formatversion": "2", "list": "categorymembers",
                                "cmtitle": "Category:Works by Banksy", "cmnamespace": "0", "cmlimit": "200"})
    listed = [m["title"] for m in json.loads(fetch(API + "?" + q, 30))["query"]["categorymembers"]]
    print("articles in Category:Works by Banksy: %d" % len(listed))
    titles = [t for t in dict.fromkeys(listed + WORKS) if t not in SKIP]
    found = {t: u for t, u in lead_images(titles).items() if t not in SKIP}
    print("articles with a lead image: %d of %d" % (len(found), len(titles)))
    credits, seen_urls = [], set()
    for title, url in sorted(found.items()):
        if url in seen_urls or url.lower().endswith(".svg"):
            continue
        seen_urls.add(url)
        name = re.sub(r'[\\/:*?"<>|]', "_", re.sub(r"\s*\((Banksy|mural)\)", "", title))
        ext = Path(urllib.parse.urlparse(url).path).suffix.lower() or ".jpg"
        original = originals / (name + ext)
        try:
            if not original.exists():
                original.write_bytes(fetch(url))
                time.sleep(1.5)  # be polite to the server
            compose(original, dest / (name + ".jpg"))
        except (OSError, ValueError) as e:
            print("skipped %s: %s" % (title, e))
            continue
        credits.append("%s\n  https://en.wikipedia.org/wiki/%s\n  %s\n" % (name, urllib.parse.quote(title.replace(" ", "_")), url))
    (dest / "credits.txt").write_text(
        "Lead images from the English Wikipedia articles on works by Banksy.\n"
        "Several are low-resolution copies Wikipedia hosts under fair use; keep them for personal viewing.\n\n"
        + "\n".join(credits), "utf-8")
    print("fitted %d images into %s" % (len(credits), dest))


if __name__ == "__main__":
    main()
