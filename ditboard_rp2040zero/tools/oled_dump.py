#!/usr/bin/env python3
"""Save the OLED frame buffer as a PNG (build the firmware with SCREENSHOT_DUMP defined).

usage: oled_dump.py PORT out.png [scale]   (needs pyserial; sends 'S' and reads the dump)
       oled_dump.py - out.png [scale]      (reads a saved dump from stdin)
"""
import struct
import sys
import zlib


def read_dump(lines):
    rows = []
    started = False
    complete = False
    for line in lines:
        line = line.strip()
        if line == "SCREEN":
            started, rows = True, []
        elif line == "END" and started:
            complete = True
            break
        elif started:
            rows.append(bytes.fromhex(line))
    if not complete or len(rows) != 8 or any(len(r) != 128 for r in rows):
        sys.exit("no complete screen dump found")
    return rows


def png(width, height, pixels):
    raw = b"".join(b"\x00" + bytes(pixels[y * width:(y + 1) * width]) for y in range(height))

    def chunk(tag, data):
        body = tag + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))

    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    port, out = sys.argv[1], sys.argv[2]
    scale = int(sys.argv[3]) if len(sys.argv) > 3 else 4
    if scale < 1:
        sys.exit("scale must be a positive integer")
    if port == "-":
        rows = read_dump(sys.stdin)
    else:
        import serial
        with serial.Serial(port, 115200, timeout=3) as ser:
            ser.write(b"S")
            rows = read_dump(l.decode("ascii", "ignore") for l in iter(ser.readline, b""))
    w, h = 128 * scale, 64 * scale
    pixels = [0] * (w * h)
    for y in range(64):
        for x in range(128):
            if rows[y // 8][x] >> (y % 8) & 1:
                for dy in range(scale):
                    base = (y * scale + dy) * w + x * scale
                    pixels[base:base + scale] = [255] * scale
    with open(out, "wb") as image:
        image.write(png(w, h, pixels))


if __name__ == "__main__":
    main()
