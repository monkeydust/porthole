"""Downloads photos from a Wikimedia Commons category (and its subcategories) into a folder.

Usage: python fetch_commons.py <Category name> <destination folder> [max photos]

Saves a 1280 px wide JPEG of each file plus credits.txt listing every file's
Commons page, author and licence.
"""
import json
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

API = "https://commons.wikimedia.org/w/api.php"
HEADERS = {"User-Agent": "PhotoFrameFetcher/1.0 (personal photo frame script)"}
WIDTH = 1280
DEPTH = 4


def fetch(url, timeout=60):
    """GET with patient retries when the server asks us to slow down."""
    for attempt in range(6):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=HEADERS), timeout=timeout) as r:
                return r.read()
        except urllib.error.HTTPError as e:
            if e.code not in (429, 503) or attempt == 5:
                raise
            wait = int(e.headers.get("Retry-After") or 0) or 5 * (attempt + 1)
            time.sleep(min(wait, 60))


def api(**params):
    params.update(format="json", formatversion="2", maxlag="5")
    time.sleep(0.5)
    return json.loads(fetch(API + "?" + urllib.parse.urlencode(params), 30))


def members(category, kind):
    """Titles of the files or subcategories directly in a category."""
    out, cont = [], {}
    while True:
        data = api(action="query", list="categorymembers", cmtitle=category, cmtype=kind, cmlimit="200", **cont)
        out += [m["title"] for m in data["query"]["categorymembers"]]
        if "continue" not in data:
            return out
        cont = data["continue"]


def collect(category, limit):
    """File titles from the category tree, breadth first, nearest categories first."""
    files, seen, level = [], {category}, [category]
    for _ in range(DEPTH + 1):
        nxt = []
        for cat in level:
            for title in members(cat, "file"):
                if title.lower().endswith((".jpg", ".jpeg")) and title not in files:
                    files.append(title)
            if len(files) >= limit * 3:
                return files
            for sub in members(cat, "subcat"):
                if sub not in seen:
                    seen.add(sub)
                    nxt.append(sub)
        level = nxt
    return files


def strip_html(text):
    return re.sub(r"\s+", " ", re.sub(r"<[^>]+>", "", text or "")).strip()


def main():
    category = "Category:" + sys.argv[1]
    dest = Path(sys.argv[2])
    limit = int(sys.argv[3]) if len(sys.argv) > 3 else 40
    dest.mkdir(parents=True, exist_ok=True)

    titles = collect(category, limit)
    print("found %d candidate files" % len(titles))
    credits, saved = [], 0
    for i in range(0, len(titles), 40):
        if saved >= limit:
            break
        data = api(action="query", titles="|".join(titles[i:i + 40]), prop="imageinfo",
                   iiprop="url|size|extmetadata", iiurlwidth=str(WIDTH))
        for page in data["query"]["pages"]:
            if saved >= limit:
                break
            info = (page.get("imageinfo") or [None])[0]
            # Skip small originals: they would look soft even on a 360 px screen once cropped.
            if not info or info.get("width", 0) < 700 or info.get("height", 0) < 700:
                continue
            name = re.sub(r'[\\/:*?"<>|]', "_", page["title"].split(":", 1)[1])
            target = dest / name
            if not target.exists():
                try:
                    target.write_bytes(fetch(info.get("thumburl") or info["url"]))
                except OSError as e:
                    print("skipped %s: %s" % (name, e))
                    continue
                time.sleep(1.5)  # be polite to the server
            meta = info.get("extmetadata", {})
            credits.append("%s\n  %s\n  Author: %s\n  Licence: %s\n" % (
                name, info.get("descriptionurl", ""), strip_html(meta.get("Artist", {}).get("value")) or "unknown",
                strip_html(meta.get("LicenseShortName", {}).get("value")) or "see page"))
            saved += 1
    (dest / "credits.txt").write_text("Photos from Wikimedia Commons, %s\n\n%s" % (category, "\n".join(credits)), "utf-8")
    print("saved %d photos to %s" % (saved, dest))


if __name__ == "__main__":
    main()
