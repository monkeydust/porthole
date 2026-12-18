"""Pulls the app images out of a full flash backup and checks them.

Usage: python extract_app.py <16 MB flash dump> [output folder]

For each firmware slot it finds the image's true length from its header,
recomputes the SHA-256 stored at the end of the image, and reports the
project name and version. With an output folder, each valid image is saved
as <project>_<version>_<slot>.bin: that file is what the stock updater
accepts, so the stock one is your way back if a slot is ever overwritten.
"""
import hashlib
import struct
import sys
from pathlib import Path

SLOTS = {"ota_0": (0x20000, 0x500000), "ota_1": (0x520000, 0x500000)}


def image(data):
    """Returns (image bytes, project, version, hash ok) or None if there is no app here."""
    if len(data) < 24 or data[0] != 0xE9:
        return None
    segments, hash_appended = data[1], data[23]
    pos = 24
    for _ in range(segments):
        if pos + 8 > len(data):
            return None
        pos += 8 + struct.unpack_from("<I", data, pos + 4)[0]
    pos = (pos + 16) & ~15  # padding, with the checksum in the last byte
    if pos + 32 > len(data):
        return None
    ok = True
    if hash_appended:
        ok = hashlib.sha256(data[:pos]).digest() == data[pos:pos + 32]
        pos += 32
    # The app description sits right after the first segment's header.
    desc = data[32:32 + 256]
    if struct.unpack_from("<I", desc, 0)[0] != 0xABCD5432:
        return data[:pos], "unknown", "unknown", ok
    version = desc[16:48].split(b"\0")[0].decode("ascii", "replace")
    project = desc[48:80].split(b"\0")[0].decode("ascii", "replace")
    return data[:pos], project, version, ok


def main():
    dump = Path(sys.argv[1]).read_bytes()
    out = Path(sys.argv[2]) if len(sys.argv) > 2 else None
    for slot, (off, size) in SLOTS.items():
        found = image(dump[off:off + size])
        if not found:
            print("%s: no app image" % slot)
            continue
        data, project, version, ok = found
        print("%s: %s %s, %d bytes, sha256 %s, stored hash %s" % (
            slot, project, version, len(data), hashlib.sha256(data).hexdigest(), "matches" if ok else "DOES NOT MATCH"))
        if out and ok:
            out.mkdir(parents=True, exist_ok=True)
            (out / ("%s_%s_%s.bin" % (project, version, slot))).write_bytes(data)


if __name__ == "__main__":
    main()
