#!/usr/bin/env python3
"""Send a .dol to the Homebrew Channel over the network (wiiload protocol 0.5).

    ./wiiload.py <wii-ip> [boot.dol]

Runs natively, so no Docker NAT sits between the Mac and the Wii.
"""
import os
import socket
import struct
import sys
import zlib


def send(host: str, path: str) -> None:
    data = open(path, "rb").read()
    packed = zlib.compress(data, 6)
    args = os.path.basename(path).encode() + b"\0\0"

    with socket.create_connection((host, 4299), timeout=15) as s:
        s.sendall(b"HAXX" + bytes([0, 5]) + struct.pack(">H", len(args)))
        s.sendall(struct.pack(">II", len(packed), len(data)))
        for i in range(0, len(packed), 4096):
            s.sendall(packed[i:i + 4096])
        s.sendall(args)
        # Let the Wii read everything before the connection closes.
        s.shutdown(socket.SHUT_WR)
        try:
            s.recv(1)
        except OSError:
            pass
    print(f"sent {path}: {len(data)} bytes ({len(packed)} compressed) to {host}")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    send(sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else "boot.dol")
