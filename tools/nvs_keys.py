"""List namespaces, keys and value types in the NVS partition of a flash dump.

Values are not printed (the partition holds Wi-Fi credentials and API keys);
only the length of strings/blobs is shown.

Usage: python nvs_keys.py <dump.bin> [nvs_offset] [nvs_size]
"""
import struct
import sys

PAGE = 4096
ENTRY = 32
TYPES = {0x01: "u8", 0x11: "i8", 0x02: "u16", 0x12: "i16", 0x04: "u32", 0x14: "i32",
         0x08: "u64", 0x18: "i64", 0x21: "str", 0x41: "blob", 0x42: "blob_data", 0x48: "blob_idx"}


def main():
    path = sys.argv[1]
    off = int(sys.argv[2], 0) if len(sys.argv) > 2 else 0x9000
    size = int(sys.argv[3], 0) if len(sys.argv) > 3 else 0x6000
    with open(path, "rb") as f:
        f.seek(off)
        nvs = f.read(size)

    namespaces = {}
    rows = []
    for p in range(0, len(nvs), PAGE):
        page = nvs[p:p + PAGE]
        state = struct.unpack_from("<I", page, 0)[0]
        if state == 0xFFFFFFFF:
            continue
        bitmap = page[32:64]
        i = 0
        while i < 126:
            st = (bitmap[i // 4] >> ((i % 4) * 2)) & 3
            if st != 2:  # 2 = written
                i += 1
                continue
            e = page[64 + i * ENTRY: 64 + (i + 1) * ENTRY]
            ns, typ, span = e[0], e[1], e[2]
            key = e[8:24].split(b"\0")[0].decode("ascii", "replace")
            if ns == 0:
                namespaces[e[24]] = key
            else:
                length = ""
                if typ in (0x21, 0x41, 0x42):
                    length = " len=%d" % struct.unpack_from("<H", e, 24)[0]
                rows.append((ns, key, TYPES.get(typ, hex(typ)) + length))
            i += max(span, 1)

    for ns, key, typ in sorted(set(rows)):
        print("%-16s %-16s %s" % (namespaces.get(ns, "ns%d" % ns), key, typ))


if __name__ == "__main__":
    main()
