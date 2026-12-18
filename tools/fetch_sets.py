"""Downloads candidate images for themed photo-frame folders from Wikimedia Commons.

Usage: python fetch_sets.py <Pictures folder> [set name ...]

For each set, candidates go to <Pictures>/<set>/originals at 1280 px wide (one
of the thumbnail sizes Wikimedia asks scripts to use), with manifest.json
recording each file's Commons page, author and licence. Review them, then run
fit_set.py to compose the keepers for the round screen.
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
MIN_SIDE = 900  # skip originals too small to look sharp

SETS = {
    "Haeckel": {
        "queries": ['Haeckel "Kunstformen der Natur" plate', "intitle:Haeckel Kunstformen der Natur 1904"],
        "max": 40,
    },
    "Planets": {
        "titles": [
            "The Earth seen from Apollo 17.jpg", "FullMoon2010.jpg", "Jupiter and its shrunken Great Red Spot.jpg",
            "Saturn during Equinox.jpg", "Venus-real color.jpg", "Pluto in True Color - High-Res.jpg",
            "Charon in True Color - High-Res.jpg", "Io highest resolution true color.jpg", "Europa-moon.jpg",
            "Callisto.jpg", "Mercury in true color.jpg", "Titan in true color.jpg", "Uranus2.jpg",
            "Neptune Full.jpg", "OSIRIS Mars true color.jpg", "Triton moon mosaic Voyager 2 (large).jpg",
            "Moon Farside LRO.jpg", "Blue Marble 2002.png", "Ganymede g1 true-edit1.jpg",
            "Mars Valles Marineris EDIT.jpg", "Earth Western Hemisphere.jpg", "Jupiter New Horizons.jpg",
            "PIA17202 - Approaching Enceladus.jpg", "Dione in natural light.jpg", "Mimas Cassini.jpg",
        ],
        "queries": ["NASA global view full disk planet true color", "full disc moon of Jupiter Galileo global mosaic",
                    "Sun Solar Dynamics Observatory full disk"],
        "max": 40,
    },
    "Tondi": {
        "queries": ["Botticelli tondo Madonna", "Doni Tondo Michelangelo", "Raphael Madonna della Seggiola",
                    "Raphael Alba Madonna", "tondo Renaissance painting Madonna Florence", "Filippo Lippi tondo"],
        "max": 36,
    },
    "Hokusai": {
        "queries": ['Hokusai "Thirty-six Views of Mount Fuji"', "Hokusai Great Wave off Kanagawa",
                    "Hokusai woodblock print waterfall", "Hiroshige One Hundred Famous Views of Edo"],
        "max": 40,
    },
    "Snowflakes": {
        "queries": ["Wilson Bentley snowflake", "Bentley snow crystal photomicrograph", "snowflake macro photograph crystal"],
        "max": 36,
    },
    "Hilma af Klint": {
        "queries": ["Hilma af Klint", "Hilma af Klint Svanen", "Hilma af Klint De tio största", "Hilma af Klint Altarbild"],
        "max": 40,
    },
    "Rose windows": {
        "queries": ["rose window stained glass cathedral interior", "rosace vitrail cathédrale", "Chartres rose window",
                    "Notre-Dame de Paris rose window", "Sainte-Chapelle rose window"],
        "max": 36,
    },
    "Star charts": {
        "queries": ["Cellarius Harmonia Macrocosmica", "celestial planisphere constellations antique chart",
                    "celestial hemisphere map constellations engraving", "Dürer celestial map"],
        "max": 36,
    },
    "Circles": {
        "queries": ["Kandinsky Several Circles", "Kandinsky circles painting", "Robert Delaunay disque", "Robert Delaunay Rythme",
                    "Robert Delaunay formes circulaires"],
        "max": 30,
    },
}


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


def api(**params):
    params.update(action="query", format="json", formatversion="2", prop="imageinfo",
                  iiprop="url|size|mime|extmetadata", iiurlwidth=str(WIDTH))
    time.sleep(1)
    return json.loads(fetch(API + "?" + urllib.parse.urlencode(params), 30)).get("query", {}).get("pages", [])


def strip_html(text):
    return re.sub(r"\s+", " ", re.sub(r"<[^>]+>", "", text or "")).strip()


def candidates(spec):
    """Pages for the set: the named files first, then search results in rank order."""
    pages = []
    titles = ["File:" + t for t in spec.get("titles", [])]
    for i in range(0, len(titles), 40):
        pages += api(titles="|".join(titles[i:i + 40]))
    for q in spec.get("queries", []):
        found = api(generator="search", gsrsearch=q + " filetype:bitmap", gsrnamespace="6", gsrlimit="30")
        pages += sorted(found, key=lambda p: p.get("index", 0))
    seen, out = set(), []
    for p in pages:
        info = (p.get("imageinfo") or [None])[0]
        if not info or p["title"] in seen:
            continue
        seen.add(p["title"])
        if info.get("mime") not in ("image/jpeg", "image/png", "image/tiff"):
            continue
        if min(info.get("width", 0), info.get("height", 0)) < MIN_SIDE:
            continue
        out.append((p["title"], info))
    return out


def main():
    pictures = Path(sys.argv[1])
    names = sys.argv[2:] or list(SETS)
    for name in names:
        spec = SETS[name]
        dest = pictures / name / "originals"
        dest.mkdir(parents=True, exist_ok=True)
        manifest_path = dest / "manifest.json"
        manifest = json.loads(manifest_path.read_text("utf-8")) if manifest_path.exists() else {}
        saved = 0
        try:
            found = candidates(spec)
        except (OSError, ValueError) as e:
            print("%s: search failed: %s" % (name, e), flush=True)
            continue
        for title, info in found:
            if saved >= spec["max"]:
                break
            stem = re.sub(r'[\\/:*?"<>|]', "_", title.split(":", 1)[1].rsplit(".", 1)[0])[:90]
            target = dest / (stem + ".jpg")
            if not target.exists():
                try:
                    target.write_bytes(fetch(info.get("thumburl") or info["url"]))
                except OSError as e:
                    print("%s: skipped %s: %s" % (name, stem, e), flush=True)
                    continue
                time.sleep(1.5)  # be polite to the server
            meta = info.get("extmetadata", {})
            manifest[target.name] = {"page": info.get("descriptionurl", ""),
                                     "author": strip_html(meta.get("Artist", {}).get("value")) or "unknown",
                                     "licence": strip_html(meta.get("LicenseShortName", {}).get("value")) or "see page"}
            saved += 1
        manifest_path.write_text(json.dumps(manifest, indent=1, ensure_ascii=False), "utf-8")
        print("%s: %d candidates" % (name, saved), flush=True)


if __name__ == "__main__":
    main()
