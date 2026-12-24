#!/usr/bin/env python3
"""Turns the dock's firmware image into the dock.bin that a player's card carries to it.

    pack_firmware.py nuno-dock.raw.bin dock.bin

Copy the result to the folder .nuno on the player's card (nuno_discs.py firmware does
that too) and put the player on the dock. dock/core/update.c reads it.
"""
import struct
import sys
import zlib

VERSION = 1


def pack(image: bytes) -> bytes:
    image += b"\xff" * (-len(image) % 128)
    return image + struct.pack("<4sIII", b"NDK1", len(image), VERSION, zlib.crc32(image))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    with open(sys.argv[1], "rb") as source:
        packed = pack(source.read())
    with open(sys.argv[2], "wb") as target:
        target.write(packed)
