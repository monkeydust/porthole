"""Publishes a fitted picture folder to your server so the device can pull from it.

Usage: python publish.py <set folder> [more set folders ...]

Uploads the folder's fitted JPEGs (not its originals) to
/opt/radar360/photos/<folder name>/ along with index.json, the list of file
names the device reads. Pictures removed locally are removed on the server.
Where it goes is read from tools/publish.json (kept out of git):

    {"host": "user@your.server.example", "remote": "/opt/radar360/photos",
     "site": "https://radar.your-host.example"}

Uses an SSH key already set up for that host.
"""
import json
import subprocess
import sys
import tempfile
from pathlib import Path

CONFIG = Path(__file__).with_name("publish.json")
MAX_BYTES = 400 * 1024  # the device refuses anything larger


def run(*cmd):
    subprocess.run(cmd, check=True)


def main():
    if not CONFIG.exists():
        sys.exit("Create %s first; the top of this file shows what goes in it." % CONFIG)
    cfg = json.loads(CONFIG.read_text("utf-8"))
    HOST, REMOTE, SITE = cfg["host"], cfg["remote"].rstrip("/"), cfg["site"].rstrip("/")
    for arg in sys.argv[1:]:
        folder = Path(arg)
        names = sorted(f.name for f in folder.glob("*.jpg") if f.stat().st_size <= MAX_BYTES)
        if not names:
            print("%s: no pictures" % folder.name)
            continue
        slug = folder.name.replace(" ", "-")
        with tempfile.TemporaryDirectory() as tmp:
            stage = Path(tmp) / slug
            stage.mkdir()
            for n in names:
                (stage / n).write_bytes((folder / n).read_bytes())
            (stage / "index.json").write_text(json.dumps(names, ensure_ascii=True), "ascii")
            run("ssh", "-o", "BatchMode=yes", HOST, "rm -rf '%s/%s' && mkdir -p '%s'" % (REMOTE, slug, REMOTE))
            run("scp", "-q", "-o", "BatchMode=yes", "-r", str(stage), "%s:%s/" % (HOST, REMOTE))
        run("ssh", "-o", "BatchMode=yes", HOST, "chmod -R a+rX /opt/radar360")
        print("%s: %d pictures at %s/%s/" % (folder.name, len(names), SITE, slug))


if __name__ == "__main__":
    main()
