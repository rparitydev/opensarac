"""Dependency-free image helpers: RGB565 decoding and PNG writing."""
import struct
import zlib


def rgb565_to_rgb(v):
    r = (v >> 11) & 0x1F
    g = (v >> 5) & 0x3F
    b = v & 0x1F
    return (r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)


def write_png(path, w, h, rgba_rows):
    """rgba_rows: iterable of h bytes-like rows, each w*4 bytes (RGBA8)."""
    raw = b"".join(b"\0" + bytes(r) for r in rgba_rows)

    def chunk(t, d):
        c = struct.pack(">I", len(d)) + t + d
        return c + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    open(path, "wb").write(png)


def pixels565_to_rows(w, h, px, transparent=None):
    """px: list of w*h RGB565 values (None = transparent)."""
    rows = []
    for y in range(h):
        row = bytearray()
        for v in px[y * w:(y + 1) * w]:
            if v is None or (transparent is not None and v == transparent):
                row += b"\0\0\0\0"
            else:
                row += bytes(rgb565_to_rgb(v)) + b"\xff"
        rows.append(row)
    return rows
