"""Gives the pictures in a set plain names that say what they show.

Usage: python rename_set.py <Pictures folder>

Each rule is (set folder, start of the current name, new name). The fitted
picture, its original, the manifest entry and credits.txt are all renamed, so
fit_set.py keeps working afterwards.
"""
import json
import sys
from pathlib import Path

RULES = [
    ("Space", "Bubble Nebula Hubble", "N11 star nursery - Large Magellanic Cloud"),
    ("Space", "Butterfly Nebula Hubble", "Twin Jet Nebula"),
    ("Space", "Carina Nebula Webb", "Carina Nebula - Cosmic Cliffs"),
    ("Space", "Cassiopeia A", "Cassiopeia A - supernova remnant"),
    ("Space", "Ceres Occator", "Ceres - Occator Crater"),
    ("Space", "Crab Nebula", "Crab Nebula"),
    ("Space", "Earth DSCOVR", "Earth - Hurricane Patricia"),
    ("Space", "Earthrise Apollo 8", "Earthrise - Earth over the Moon"),
    ("Space", "Ganymede Juno", "Ganymede - moon of Jupiter"),
    ("Space", "Helix Nebula", "Helix Nebula"),
    ("Space", "Hourglass Nebula", "Hourglass Nebula"),
    ("Space", "Hubble Ultra Deep Field", "Distant galaxies - Hubble deep field"),
    ("Space", "Hyperion Cassini", "Hyperion - moon of Saturn"),
    ("Space", "Iapetus", "Iapetus - moon of Saturn"),
    ("Space", "Io Juno volcano", "Io - moon of Jupiter"),
    ("Space", "Miranda Voyager", "Miranda - moon of Uranus"),
    ("Space", "Moon far side Earth", "The Moon crossing Earth"),
    ("Space", "NGC 1300", "NGC 1300 - barred spiral galaxy"),
    ("Space", "Orion Nebula Hubble", "Orion Nebula"),
    ("Space", "Phobos Mars moon", "Phobos - moon of Mars"),
    ("Space", "Pinwheel Galaxy", "Pinwheel Galaxy"),
    ("Space", "Pluto heart", "Pluto"),
    ("Space", "Ring Nebula", "Ring Nebula"),
    ("Space", "Rosette Nebula", "Rosette Nebula"),
    ("Space", "Saturn rings Cassini", "Saturn - backlit by the Sun"),
    ("Space", "Sombrero Galaxy", "Sombrero Galaxy"),
    ("Space", "Supernova 1987A", "Supernova 1987A"),
    ("Space", "Tycho supernova", "Tycho - supernova remnant"),
    ("Space", "Venus Magellan", "Venus"),
    ("Space", "comet 67P", "Comet 67P"),
    ("Space", "sunspot close-up", "Sunspot - close-up of the Sun"),
    ("Space", "total solar eclipse", "Solar eclipse 2017 - diamond ring"),
    ("Planets", "An _EPIC_ View of Earth", "Earth"),
    ("Planets", "Charon", "Charon - moon of Pluto"),
    ("Planets", "Dione", "Dione - moon of Saturn"),
    ("Planets", "Earth Western Hemisphere", "Earth - Western Hemisphere"),
    ("Planets", "Europa", "Europa - moon of Jupiter"),
    ("Planets", "FullMoon2010", "The Moon"),
    ("Planets", "Io highest", "Io - moon of Jupiter"),
    ("Planets", "Jupiter and its", "Jupiter"),
    ("Planets", "Mars Valles Marineris", "Mars - Valles Marineris"),
    ("Planets", "Mercury", "Mercury"),
    ("Planets", "Mimas", "Mimas - moon of Saturn"),
    ("Planets", "Moon Farside", "The Moon - far side"),
    ("Planets", "Neptune", "Neptune"),
    ("Planets", "OSIRIS Mars", "Mars"),
    ("Planets", "PIA17202", "Enceladus - moon of Saturn"),
    ("Planets", "Pluto in True Color", "Pluto"),
    ("Planets", "Saturn during Equinox", "Saturn"),
    ("Planets", "The Earth seen from Apollo 17", "Earth from Apollo 17"),
    ("Planets", "Triton", "Triton - moon of Neptune"),
    ("Planets", "Uranus", "Uranus"),
]


def main():
    pictures = Path(sys.argv[1])
    for folder, start, new in RULES:
        base = pictures / folder
        manifest_path = base / "originals" / "manifest.json"
        manifest = json.loads(manifest_path.read_text("utf-8")) if manifest_path.exists() else {}
        credits_path = base / "credits.txt"
        credits = credits_path.read_text("utf-8") if credits_path.exists() else ""
        for d in (base, base / "originals"):
            for f in sorted(d.glob("*.jpg")):
                if not f.stem.startswith(start) or f.stem == new:
                    continue
                target = f.with_name(new + ".jpg")
                if target.exists():
                    print("%s: %s already exists, left %s alone" % (folder, target.name, f.name))
                    continue
                if d != base and f.name in manifest:
                    manifest[target.name] = manifest.pop(f.name)
                credits = credits.replace(f.stem + "\n", new + "\n")
                f.rename(target)
        if manifest:
            manifest_path.write_text(json.dumps(manifest, indent=1, ensure_ascii=False), "utf-8")
        if credits:
            credits_path.write_text(credits, "utf-8")
    for folder in sorted({r[0] for r in RULES}):
        names = sorted(f.stem for f in (pictures / folder).glob("*.jpg"))
        print("%s (%d): %s" % (folder, len(names), "; ".join(names)))


if __name__ == "__main__":
    main()
