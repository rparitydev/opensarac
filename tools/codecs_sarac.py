"""Decoders for SARAC data formats. See docs/formats/*.md for the specs.

Each function cites the original routine in SARAC.EXE it reimplements.
"""
import struct


def lzw16_decode(data: bytes) -> bytes:
    """Port of FUN_0056d2b0: LZW with fixed 16-bit little-endian codes.

    - codes 0..255: literal bytes; 0x101: end of block (dictionary reset);
      a block starting with 0x101 ends the stream. Dictionary grows from 0x102 up to 0x3FFF.
    - The caller (FUN_004925e0) appends 0x0101 to the data, so a missing terminator is fine.
    """
    codes = struct.unpack_from("<%dH" % (len(data) // 2), data)
    codes = list(codes) + [0x101, 0x101]
    out = bytearray()
    pos = 0
    while True:
        first = codes[pos]
        pos += 1
        if first == 0x101:
            break
        # per block dictionary: strings stored as bytes
        dic = {}
        def get(c):
            return bytes([c]) if c < 256 else dic[c]
        prev = get(first)
        out += prev
        nxt = 0x102
        while True:
            c = codes[pos]
            pos += 1
            if c == 0x101:
                break
            if c < nxt and (c < 256 or c in dic):
                cur = get(c)
            else:  # KwKwK case
                cur = prev + prev[:1]
            out += cur
            if nxt < 0x4000:
                dic[nxt] = prev + cur[:1]
                nxt += 1
            prev = cur
    return bytes(out)


def decode_clz(data: bytes, bpp: int = 2):
    """*.CLZ / *.BLZ: u16 width, u16 height, LZW16 stream of width*height RGB565 pixels.

    Reimplements FUN_00492f70 -> FUN_004925e0 (extension '?LZ').
    Returns (w, h, list_of_u16_pixels).
    """
    w, h = struct.unpack_from("<HH", data)
    raw = lzw16_decode(data[4:])
    n = w * h
    if len(raw) < n * bpp:
        raw = raw + b"\0" * (n * bpp - len(raw))
    return w, h, list(struct.unpack_from("<%dH" % n, raw))


def decode_ccc(data: bytes):
    """*.CCC: u16 width, u16 height, uncompressed RGB565."""
    w, h = struct.unpack_from("<HH", data)
    return w, h, list(struct.unpack_from("<%dH" % (w * h), data, 4))


def decode_rle(data: bytes):
    """*.RLE (8-bit masks): u16 w, u16 h, u8 mode, payload. Port of FUN_00492450 and
    FUN_0056d5f5 (mode 0), FUN_0056d630 (mode 1), FUN_0056d679 (mode 2).

    mode 0: (count, value) byte pairs.
    mode 1: u8 pal[2]; each byte: count = b & 0x7F, value = pal[b >> 7].
    mode 2: u8 n, u8 pal[n]; triples (c1, b, c2): c1 x pal[b & 15], then c2 x pal[b >> 4].
    Returns (w, h, bytes of w*h).
    """
    w, h, mode = struct.unpack_from("<HHB", data)
    p = 5
    out = bytearray()
    if mode == 0:
        while p + 1 < len(data):
            out += bytes([data[p + 1]]) * data[p]
            p += 2
    elif mode == 1:
        pal = data[p:p + 2]
        p += 2
        for b in data[p:]:
            out += bytes([pal[b >> 7]]) * (b & 0x7F)
    elif mode == 2:
        n = data[p]
        pal = data[p + 1:p + 1 + n] + b"\0" * 16
        p += 1 + n
        while p + 2 < len(data) + 0:
            c1, b, c2 = data[p], data[p + 1], data[p + 2]
            out += bytes([pal[b & 15]]) * c1 + bytes([pal[b >> 4]]) * c2
            p += 3
    else:
        raise ValueError("unknown RLE mode %d" % mode)
    n = w * h
    return w, h, bytes(out[:n]) + b"\0" * max(0, n - len(out))


def decode_fl2(data: bytes):
    """Animated dialog title *.FL2 (Flick.cpp; docs/formats/images.md "FL2").

    FLC-like: 128-byte header (u16 magic 0xAF12 at +4, frames +6, width +8, height +0xA, depth 16 +0xC,
    first frame offset +0x50, 0 = 0x80). Frames (u32 size, u16 0xF1FA, 10 more bytes) contain chunks (u32 size,
    u16 type); the game files only use type 0xAA (FUN_0044e670) whose u16 subtype is 0xF (full picture: per row
    s16 n, n <= 0: copy -n pixels, else repeat the next pixel n times) or 7 (delta: u16 first row, u16 end row; per
    row tokens 0x7FFF x = set column, 0 = end of row, n < 0: copy -n pixels, n > 0: n times the next pixel; the
    column is NOT reset at a new row). Pixels RGB565 (the "...5.FL2" twin is RGB555). Returns (w, h, frames) with
    every frame a full list of w*h pixels (the canvas persists between frames)."""
    magic, nframes, w, h = struct.unpack_from('<HHHH', data, 4)
    if magic != 0xAF12:
        raise ValueError('no FL2')
    off = struct.unpack_from('<I', data, 0x50)[0] or 0x80
    canvas = [0] * (w * h)
    frames = []
    for _ in range(nframes):
        fsize, ftype = struct.unpack_from('<IH', data, off)
        if ftype != 0xF1FA:
            raise ValueError('bad frame at %#x' % off)
        q, end = off + 16, off + fsize
        while q + 6 <= end:
            csize, ctype = struct.unpack_from('<IH', data, q)
            if ctype == 0xAA:
                _fl2_chunk(data, q + 6, q + csize, canvas, w, h)
            q += csize
        frames.append(list(canvas))
        off = end
    return w, h, frames


def _fl2_chunk(d, p, end, cv, w, h):
    def s16(i):
        return struct.unpack_from('<h', d, i)[0]

    def u16(i):
        return struct.unpack_from('<H', d, i)[0]
    sub = u16(p)
    p += 2
    if sub == 0xF:
        for y in range(h):
            x = 0
            while x < w:
                n = s16(p); p += 2
                if n <= 0:
                    for k in range(-n):
                        cv[y * w + x + k] = u16(p + 2 * k)
                    p += -2 * n; x += -n
                else:
                    v = u16(p); p += 2
                    for k in range(n):
                        cv[y * w + x + k] = v
                    x += n
    elif sub == 7:
        y0, y1 = u16(p), u16(p + 2)
        p += 4
        x = 0
        for y in range(y0, y1):
            while True:
                n = u16(p); p += 2
                if n == 0x7FFF:
                    x = u16(p); n = u16(p + 2); p += 4
                if n == 0:
                    break
                n = n - 0x10000 if n & 0x8000 else n
                if n < 0:
                    for k in range(-n):
                        cv[y * w + x + k] = u16(p + 2 * k)
                    p += -2 * n; x += -n
                else:
                    v = u16(p); p += 2
                    for k in range(n):
                        cv[y * w + x + k] = v
                    x += n
    else:
        return  # other subtypes (the files hold 8-byte chunks with 0xAA) are ignored like in FUN_0044e670
    if p > end:
        raise ValueError('FL2 chunk overrun')


def decrypt_bfile(buf: bytes, key: bytes) -> bytes:
    """Port of FUN_00578370: whole-file cipher of text-derived '$' files (TX$, CL$, CI$, ...),
    applied by FUN_00488030 after loading. Same chain as phase 2 of the .ALL directory cipher
    (tools/allx.py decrypt4) but without byte swaps. Trailing len%4 bytes stay unchanged."""
    n = len(buf)
    cnt = n >> 2
    if cnt == 0:
        return bytes(buf)
    kd = struct.unpack("<32I", key)
    w = list(struct.unpack_from("<%dI" % cnt, buf))
    ror = lambda x, s: ((x >> s) | (x << (32 - s))) & 0xFFFFFFFF  # noqa: E731
    t = ror(w[0], 13)
    w[0] = t ^ n ^ 0xAAAAAAAA ^ kd[0]
    prev = t
    for i in range(1, cnt):
        cur = ror(w[i], 13)
        w[i] = (ror(prev, 19) & kd[(i - 1) & 31]) ^ cur   # rol(prev,13) == raw[i-1]
        prev = cur
    out = bytearray(buf)
    struct.pack_into("<%dI" % cnt, out, 0, *w)
    return bytes(out)
