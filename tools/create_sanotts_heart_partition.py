#!/usr/bin/env python3
"""Build the raw internal-flash sanoTTS Heart voice partition."""
import argparse
import pathlib
import struct
import zlib

MAGIC = b"SNTHQ81\0"
VERSION = 1
HEADER_SIZE = 64
FILES = ("front_q8.bin", "model_q8.bin")


def align16(value):
    return (value + 15) & ~15


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path)
    parser.add_argument("--partition-size", required=True, type=lambda v: int(v, 0))
    args = parser.parse_args()

    payloads = [(args.input / name).read_bytes() for name in FILES]
    cursor = HEADER_SIZE
    entries = []
    image = bytearray(b"\xff" * args.partition_size)
    for payload in payloads:
        cursor = align16(cursor)
        end = cursor + len(payload)
        if end > len(image):
            raise SystemExit(f"model data exceeds partition by {end-len(image)} bytes")
        image[cursor:end] = payload
        entries.append((cursor, len(payload), zlib.crc32(payload) & 0xffffffff))
        cursor = end

    header = bytearray(MAGIC)
    header.extend(struct.pack("<II", VERSION, len(entries)))
    for entry in entries:
        header.extend(struct.pack("<III", *entry))
    header.extend(struct.pack("<I", zlib.crc32(header) & 0xffffffff))
    if len(header) > HEADER_SIZE:
        raise SystemExit("partition header overflow")
    image[:len(header)] = header
    args.output.write_bytes(image)
    print(f"wrote {args.output}: payload={cursor} partition={len(image)}")


if __name__ == "__main__":
    main()
