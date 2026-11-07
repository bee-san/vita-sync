#!/usr/bin/env python3
"""Writes a param.sfo with the field sizes Sony's tools use (vita-mksfoex -e gives TITLE, STITLE and
CONTENT_ID smaller fields, and the system then refuses to install a VPK whose param2.sfo has them).

    python3 tools/make_sfo.py out.sfo -s TITLE_ID=ABCD00002 -s CATEGORY=gdd -d ATTRIBUTE=528384 ...

-s KEY=text adds a string, -d KEY=number a 32-bit number."""
import struct
import sys

# Field sizes in Sony-built SFOs (BGFTP's param2.sfo, for example).
SIZES = {"APP_VER": 8, "CATEGORY": 4, "CONTENT_ID": 48, "INSTALL_DIR_ADDCONT": 12, "INSTALL_DIR_SAVEDATA": 12,
         "PSP2_DISP_VER": 8, "STITLE": 52, "TITLE": 128, "TITLE_ID": 12, "VERSION": 8}


def build(values):
    keys = sorted(values)
    key_table = b"".join(k.encode() + b"\0" for k in keys)
    key_table += b"\0" * (-len(key_table) % 4)
    key_start = 0x14 + 16 * len(keys)
    data_start = key_start + len(key_table)
    index, data, key_off = b"", b"", 0
    for k in keys:
        v = values[k]
        if isinstance(v, int):
            fmt, raw, size = 0x0404, struct.pack("<I", v), 4
        else:
            raw = v.encode() + b"\0"
            size = SIZES.get(k, (len(raw) + 3) & ~3)
            if len(raw) > size:
                sys.exit(f"{k} is longer than {size - 1} bytes")
            fmt = 0x0204
        index += struct.pack("<HHIII", key_off, fmt, len(raw), size, len(data))
        data += raw + b"\0" * (size - len(raw))
        key_off += len(k) + 1
    header = struct.pack("<4sIIII", b"\0PSF", 0x101, key_start, data_start, len(keys))
    return header + index + key_table + data


def main(argv):
    if len(argv) < 3 or (len(argv) - 1) % 2:  # out.sfo, then flag/value pairs
        sys.exit(__doc__)
    out, values = argv[0], {}
    for flag, pair in zip(argv[1::2], argv[2::2]):
        key, _, value = pair.partition("=")
        if flag == "-s":
            values[key] = value
        elif flag == "-d":
            values[key] = int(value, 0)
        else:
            sys.exit(__doc__)
    with open(out, "wb") as f:
        f.write(build(values))


main(sys.argv[1:])
