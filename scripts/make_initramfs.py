#!/usr/bin/env python3
"""Build the tiny named-image initramfs blob used by the M2 kernel.

Format (little endian):
    magic[8] = "XNUI0002"
    u32 count
    count entries: name[32], u64 data_offset, u64 data_size
    payload bytes
"""
import struct
import sys
from pathlib import Path

MAGIC = b"XNUI0002"
ENTRY = struct.Struct("<128sQQ")


def main() -> None:
    if len(sys.argv) < 4:
        raise SystemExit("usage: make_initramfs.py OUT NAME=FILE [NAME=FILE ...]")
    out = Path(sys.argv[1])
    specs = []
    for arg in sys.argv[2:]:
        if "=" not in arg:
            raise SystemExit(f"bad initramfs spec: {arg}")
        name, path = arg.split("=", 1)
        name_b = name.encode()
        if not name_b or len(name_b) > 127:
            raise SystemExit(f"bad initramfs name: {name}")
        specs.append((name_b, Path(path).read_bytes()))

    header_size = 8 + 4 + ENTRY.size * len(specs)
    payload = bytearray()
    entries = bytearray()
    offset = header_size
    for name, data in specs:
        entries += ENTRY.pack(name, offset, len(data))
        payload += data
        offset += len(data)

    out.write_bytes(MAGIC + struct.pack("<I", len(specs)) + entries + payload)


if __name__ == "__main__":
    main()
