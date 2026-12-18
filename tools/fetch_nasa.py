"""Downloads candidate space images from NASA's Image and Video Library.

Usage: python fetch_nasa.py <set folder> [results per query] [file of search terms, one per line]

Each search term below contributes its best-matching result(s). Candidates go
to <set folder>/originals with manifest.json recording each image's NASA page.
Review them, then run fit_set.py to compose the keepers for the round screen.
"""
import json
import re
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

SEARCH = "https://images-api.nasa.gov/search"
HEADERS = {"User-Agent": "PhotoFrameFetcher/1.0 (personal photo frame script)"}

# Subjects chosen because they are round, or centred, and read well at 360 px.
QUERIES = [
    # ring- and bubble-shaped nebulae
    "Helix Nebula", "Ring Nebula", "Southern Ring Nebula Webb", "Cat's Eye Nebula", "Bubble Nebula Hubble",
    "Eskimo Nebula", "Hourglass Nebula", "Butterfly Nebula Hubble", "Rosette Nebula", "Supernova 1987A rings",
    # round supernova remnants
    "Cassiopeia A", "Tycho supernova remnant", "Crab Nebula", "Kepler supernova remnant",
    # galaxies, mostly face-on
    "Whirlpool Galaxy", "Pinwheel Galaxy", "Phantom Galaxy Webb", "Cartwheel Galaxy Webb", "Sombrero Galaxy",
    "Andromeda Galaxy", "Hoag's Object", "NGC 1300 barred spiral", "Hubble Ultra Deep Field",
    # nebulae with a strong centre
    "Pillars of Creation", "Carina Nebula Webb cosmic cliffs", "Orion Nebula Hubble", "Horsehead Nebula", "Tarantula Nebula Webb",
    # the Sun
    "Sun Solar Dynamics Observatory full disk", "solar flare SDO", "total solar eclipse corona", "sunspot close-up",
    # planets and moons, beyond the plain discs already in the Planets folder
    "Jupiter south pole Juno cyclones", "Jupiter Great Red Spot Juno", "Saturn hexagon north pole", "Saturn rings Cassini backlit",
    "Io Juno volcano", "Europa Juno", "Ganymede Juno", "Enceladus plumes", "Iapetus", "Hyperion Cassini", "Miranda Voyager",
    "Phobos Mars moon", "Ceres Occator", "Vesta Dawn", "asteroid Bennu", "comet 67P", "Pluto heart New Horizons",
    "Earthrise Apollo 8", "Earth DSCOVR EPIC", "Moon far side Earth DSCOVR", "Pale Blue Dot", "Mars global mosaic Viking",
    "Venus Magellan global", "Titan Cassini infrared", "Neptune Webb rings", "Uranus Webb rings",
]


def fetch(url, timeout=60):
    for attempt in range(4):
        try:
            with urllib.request.urlopen(urllib.request.Request(url, headers=HEADERS), timeout=timeout) as r:
                return r.read()
        except urllib.error.HTTPError as e:
            if e.code not in (429, 500, 502, 503) or attempt == 3:
                raise
            time.sleep(5 * (attempt + 1))


def best_size(nasa_id):
    """Prefers the ~1920 px rendition, then smaller ones, then the original."""
    listing = json.loads(fetch("https://images-api.nasa.gov/asset/" + urllib.parse.quote(nasa_id)))
    hrefs = [i["href"] for i in listing["collection"]["items"]]
    for suffix in ("~large.jpg", "~medium.jpg", "~orig.jpg", "~small.jpg"):
        for h in hrefs:
            if h.endswith(suffix):
                return h.replace("http://", "https://").replace(" ", "%20")
    return None


def main():
    dest = Path(sys.argv[1]) / "originals"
    per_query = int(sys.argv[2]) if len(sys.argv) > 2 else 1
    queries = [q.strip() for q in Path(sys.argv[3]).read_text('utf-8').splitlines() if q.strip()] if len(sys.argv) > 3 else QUERIES
    dest.mkdir(parents=True, exist_ok=True)
    manifest_path = dest / "manifest.json"
    manifest = json.loads(manifest_path.read_text("utf-8")) if manifest_path.exists() else {}
    manifest["_source"] = "Images from NASA's Image and Video Library (images.nasa.gov)."
    seen = {m.get("id") for k, m in manifest.items() if isinstance(m, dict)}

    for q in queries:
        try:
            data = json.loads(fetch(SEARCH + "?" + urllib.parse.urlencode({"q": q, "media_type": "image", "page_size": "8"})))
        except (OSError, ValueError) as e:
            print("search failed for %s: %s" % (q, e), flush=True)
            continue
        taken = 0
        for item in data.get("collection", {}).get("items", []):
            if taken >= per_query:
                break
            meta = (item.get("data") or [{}])[0]
            nasa_id = meta.get("nasa_id")
            if not nasa_id or nasa_id in seen:
                continue
            try:
                url = best_size(nasa_id)
                if not url:
                    continue
                stem = re.sub(r'[\\/:*?"<>|]', "_", "%s - %s" % (q, meta.get("title", nasa_id)))[:90].strip()
                (dest / (stem + ".jpg")).write_bytes(fetch(url, 120))
            except (OSError, ValueError, KeyError) as e:
                print("skipped %s (%s): %s" % (q, nasa_id, e), flush=True)
                continue
            seen.add(nasa_id)
            manifest[stem + ".jpg"] = {"id": nasa_id, "page": "https://images.nasa.gov/details/" + urllib.parse.quote(nasa_id),
                                       "author": meta.get("secondary_creator") or meta.get("photographer") or meta.get("center") or "NASA",
                                       "licence": "NASA media, generally public domain; see page"}
            taken += 1
            time.sleep(0.5)
        if not taken:
            print("nothing for %s" % q, flush=True)
    manifest_path.write_text(json.dumps(manifest, indent=1, ensure_ascii=False), "utf-8")
    print("candidates in %s: %d" % (dest, len(list(dest.glob("*.jpg")))), flush=True)


if __name__ == "__main__":
    main()
