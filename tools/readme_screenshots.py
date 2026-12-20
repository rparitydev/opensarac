#!/usr/bin/env python3
"""Renders the screenshots of the README (docs/screenshots/*.png) with the headless screenshot mode of the client.

Needs a build (opensarac) and the game data. Each picture is written as a plain RGB PNG with only the IHDR, IDAT and
IEND chunks (no metadata), so a new run with the same data and build gives the same files.

Usage: python3 -I tools/readme_screenshots.py --data <game dir> [--bin build-rel/opensarac] [--out docs/screenshots]
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile
import zlib

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..'))

# file name -> options of "opensarac --shot"
SHOTS = {
    'sea.png': ['--state', 'world', '--view', 'external', '--sim', '20'],
    'cockpit.png': ['--state', 'world'],
    'city.png': ['--state', 'city'],
    # an empty cargo bay, the category "weapons", five lines down in the goods list
    'shop.png': ['--state', 'shop', '--clicks', '203,117;100,388' + ';465,428' * 5],
    'map.png': ['--state', 'refinery-map'],
    'radio.png': ['--state', 'radio'],
}


def bmp_to_png(bmp, png):
    """24-bit uncompressed BMP (as the client writes it) -> RGB PNG without metadata."""
    data = open(bmp, 'rb').read()
    if data[:2] != b'BM':
        sys.exit(f'{bmp}: not a BMP file')
    offset, = struct.unpack_from('<I', data, 10)
    w, h, _, bpp, comp = struct.unpack_from('<iiHHI', data, 18)
    if bpp != 24 or comp != 0:
        sys.exit(f'{bmp}: expected an uncompressed 24-bit BMP')
    stride = (w * 3 + 3) & ~3
    rows = []
    for y in range(abs(h)):
        src = y if h < 0 else abs(h) - 1 - y  # positive height: bottom-up rows
        line = data[offset + src * stride: offset + src * stride + w * 3]
        rgb = bytearray(line)
        rgb[0::3], rgb[2::3] = line[2::3], line[0::3]  # BGR -> RGB
        rows.append(b'\0' + bytes(rgb))

    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xFFFFFFFF)

    out = b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, abs(h), 8, 2, 0, 0, 0))
    out += chunk(b'IDAT', zlib.compress(b''.join(rows), 9)) + chunk(b'IEND', b'')
    open(png, 'wb').write(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--data', required=True, help='directory of the game installation')
    ap.add_argument('--bin', default=os.path.join(ROOT, 'build-rel', 'opensarac'))
    ap.add_argument('--out', default=os.path.join(ROOT, 'docs', 'screenshots'))
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    with tempfile.TemporaryDirectory() as tmp:
        for name, opts in SHOTS.items():
            bmp = os.path.join(tmp, name + '.bmp')
            subprocess.run([a.bin, '--data', a.data, '--shot', bmp] + opts, check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            bmp_to_png(bmp, os.path.join(a.out, name))
            print(os.path.join(a.out, name))


if __name__ == '__main__':
    main()
