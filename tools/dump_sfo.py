#!/usr/bin/env python3
"""Prints the keys and values of a param.sfo: python3 tools/dump_sfo.py build-vita/vita_sync.vpk_param.sfo"""
import struct
import sys

data = open(sys.argv[1], "rb").read()
magic, _version, key_start, data_start, count = struct.unpack_from("<4sIIII", data, 0)
if magic != b"\0PSF":
    sys.exit("not an SFO")
for i in range(count):
    key_off, fmt, length, _max_len, data_off = struct.unpack_from("<HHIII", data, 20 + 16 * i)
    key = data[key_start + key_off:data.index(b"\0", key_start + key_off)].decode()
    raw = data[data_start + data_off:data_start + data_off + length]
    value = struct.unpack("<I", raw)[0] if fmt == 0x0404 else raw.rstrip(b"\0").decode()
    print(f"{key:20} {value!r}" + (f"  (0x{value:x})" if isinstance(value, int) else ""))
