#!/usr/bin/env python3
"""Convert all extracted images (CCC, CLZ, BLZ, RLE) to PNG.

    tools/export_images.py out/raw out/png
Prints a summary of failures (size mismatches etc.).
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from codecs_sarac import decode_ccc, decode_clz, decode_rle, lzw16_decode  # noqa: E402
from imgio import pixels565_to_rows, write_png  # noqa: E402
import struct  # noqa: E402


def gray_rows(w, h, data):
    return [bytes(b for v in data[y * w:(y + 1) * w] for b in (v, v, v, 255)) for y in range(h)]


def main(src, dst):
    ok = bad = 0
    for root, _, files in os.walk(src):
        for fn in files:
            ext = fn.rsplit(".", 1)[-1].upper()
            if ext not in ("CCC", "CLZ", "BLZ", "RLE"):
                continue
            p = os.path.join(root, fn)
            d = open(p, "rb").read()
            out = os.path.join(dst, os.path.relpath(p, src)) + ".png"
            os.makedirs(os.path.dirname(out), exist_ok=True)
            try:
                if ext == "CCC":
                    w, h, px = decode_ccc(d)
                    rows = pixels565_to_rows(w, h, px)
                elif ext == "CLZ":
                    w, h = struct.unpack_from("<HH", d)
                    raw = lzw16_decode(d[4:])
                    if len(raw) != w * h * 2:
                        print(f"size mismatch {p}: {len(raw)} != {w*h*2}")
                    w, h, px = decode_clz(d)
                    rows = pixels565_to_rows(w, h, px)
                elif ext == "BLZ":
                    w, h = struct.unpack_from("<HH", d)
                    raw = lzw16_decode(d[4:])
                    if len(raw) != w * h:
                        print(f"size mismatch {p}: {len(raw)} != {w*h}")
                    rows = gray_rows(w, h, raw[:w * h].ljust(w * h, b"\0"))
                else:
                    w, h, raw = decode_rle(d)
                    rows = gray_rows(w, h, raw)
                if w == 0 or h == 0:
                    continue
                write_png(out, w, h, rows)
                ok += 1
            except Exception as e:  # noqa: BLE001
                print(f"FAIL {p}: {e!r}")
                bad += 1
    print(f"ok={ok} failed={bad}")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
