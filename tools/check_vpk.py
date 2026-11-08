#!/usr/bin/env python3
"""Check the release package is a foreground-only Vita Sync update."""
import argparse
import struct
import zipfile
from pathlib import PurePosixPath


def sfo_values(data):
    magic, version, keys, values, count = struct.unpack_from("<4sIIII", data)
    if magic != b"\0PSF" or version != 0x101:
        raise ValueError("invalid SFO header")
    result = {}
    for i in range(count):
        key_off, fmt, length, maximum, value_off = struct.unpack_from("<HHIII", data, 20 + i * 16)
        if length > maximum or values + value_off + maximum > len(data):
            raise ValueError("invalid SFO field bounds")
        begin = keys + key_off
        key = data[begin:data.index(b"\0", begin)].decode("utf-8")
        raw = data[values + value_off:values + value_off + length]
        result[key] = struct.unpack("<I", raw)[0] if fmt == 0x0404 else raw.rstrip(b"\0").decode("utf-8")
    return result


def check(path, app_version="01.10"):
    with zipfile.ZipFile(path) as package:
        names = package.namelist()
        if len(names) != len(set(names)):
            raise ValueError("duplicate package entries")
        for name in names:
            entry = PurePosixPath(name)
            if entry.is_absolute() or ".." in entry.parts:
                raise ValueError(f"unsafe package path: {name}")
            if entry.name.lower() in {"eboot2.bin", "param2.sfo", "builtin.h", "config.ini"}:
                raise ValueError(f"unexpected background component or credentials: {name}")
        required = {"eboot.bin", "sce_sys/param.sfo", "sce_sys/icon0.png",
                    "sce_sys/livearea/contents/bg.png", "sce_sys/livearea/contents/startup.png",
                    "sce_sys/livearea/contents/template.xml"}
        if not required.issubset(names):
            raise ValueError(f"missing package files: {required - set(names)}")
        damaged = package.testzip()
        if damaged:
            raise ValueError(f"bad ZIP checksum: {damaged}")
        eboot = package.read("eboot.bin")
        if len(eboot) < 64 or eboot[:4] != b"SCE\0":
            raise ValueError("eboot.bin is not a Vita SELF")
        values = sfo_values(package.read("sce_sys/param.sfo"))
        for key, expected in {"TITLE_ID": "VSYN00011", "APP_VER": app_version, "CATEGORY": "gd"}.items():
            if values.get(key) != expected:
                raise ValueError(f"{key}: expected {expected!r}, got {values.get(key)!r}")
    print(f"VPK ok: VSYN00011 {app_version}, foreground app, no background executable")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vpk")
    parser.add_argument("--app-version", default="01.10")
    args = parser.parse_args()
    try:
        check(args.vpk, args.app_version)
    except (ValueError, OSError, KeyError, struct.error, zipfile.BadZipFile) as error:
        parser.exit(1, f"VPK check failed: {error}\n")
