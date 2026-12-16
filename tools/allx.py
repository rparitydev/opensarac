#!/usr/bin/env python3
"""Reader/extractor for SARAC ".ALL" containers ("All in one!").

Format: docs/formats/all_container.md. Reimplements SARAC.EXE FUN_00486570 (open),
FUN_005783e6 (cipher type 4) and FUN_0057832a (cipher type 3).

    tools/allx.py list  assets/GameFiles/Sarac/DATA.ALL
    tools/allx.py extract assets/GameFiles/Sarac/DATA.ALL out/DATA
    tools/allx.py extract-all assets/GameFiles/Sarac out/all   # DATA.ALL + DAxx.ALL overrides
"""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

MAGIC = b"All in one!\0"
DIR_ENTRY = 0x30
KEY_VA = 0x5C2EEC  # in SARAC.EXE; 128 bytes
_KEY = None


def key():
    """128-byte key, read from the original EXE (not redistributed in this repo)."""
    global _KEY
    if _KEY is None:
        from pe import PE
        exe = os.environ.get("SARAC_EXE") or os.path.join(HERE, "..", "assets", "GameFiles", "Sarac", "SARAC.EXE")
        _KEY = PE(exe).read_va(KEY_VA, 128)
    return _KEY


def _ror(x, n):
    return ((x >> n) | (x << (32 - n))) & 0xFFFFFFFF


def _rol(x, n):
    return ((x << n) | (x >> (32 - n))) & 0xFFFFFFFF


def _swap16lo(x):
    """xchg bh,bl: swap the two low bytes of a dword."""
    return (x & 0xFFFF0000) | ((x & 0xFF) << 8) | ((x >> 8) & 0xFF)


def decrypt4(buf: bytearray, k: bytes = None) -> bytearray:
    """In-place decrypt, exact port of FUN_005783e6 (see disassembly in docs)."""
    k = k or key()
    n = len(buf)
    # phase 1: key-driven byte swaps, from the end towards the start
    if n >= 0x40:
        i = n - 0x21
        ki = i & 0x7F
        for _ in range(n - 0x20):
            j = i + (k[ki] & 0x1F) + 1
            buf[i], buf[j] = buf[j], buf[i]
            ki = 0x7F if ki == 0 else ki - 1
            i -= 1
    # phase 2: chained dword transform
    if n == 0:
        return buf
    kd = struct.unpack("<32I", k)
    cnt = n >> 2
    if cnt == 0:
        return buf  # original would misbehave; never happens for real data
    words = list(struct.unpack_from("<%dI" % cnt, buf))
    t = _ror(_swap16lo(words[0]), 13)
    words[0] = t ^ n ^ 0xAAAAAAAA ^ kd[0]
    prev = t
    ki = 0
    for w in range(1, cnt):
        raw_prev = _swap16lo(_rol(prev, 13))
        cur = _ror(_swap16lo(words[w]), 13)
        words[w] = (raw_prev & kd[ki]) ^ cur
        ki = (ki + 1) & 31
        prev = cur
    struct.pack_into("<%dI" % cnt, buf, 0, *words)
    return buf


def decrypt3(buf: bytearray) -> bytearray:
    """Port of FUN_0057832a (cipher type 3). **unverified** – no type-3 file known."""
    n = len(buf)
    cl = 0
    cnt = n >> 2
    for w in range(cnt):
        c = ((cnt - w) ^ 0x57) & 0xFF
        cl = c
        v = struct.unpack_from("<I", buf, w * 4)[0] ^ 0x74180969
        struct.pack_into("<I", buf, w * 4, _ror(v, c & 31) if c & 31 else v)
    for i in range(cnt * 4, n):
        buf[i] ^= cl
    return buf


class AllFile:
    def __init__(self, path):
        self.path = path
        self.f = open(path, "rb")
        hdr = self.f.read(16)
        if hdr[:12] != MAGIC:
            raise ValueError(f"{path}: not an 'All in one!' container")
        self.cipher, self.flag = hdr[12], hdr[13]
        (self.count,) = struct.unpack_from("<h", hdr, 14)
        self.f.seek(-self.count * DIR_ENTRY, 2)
        self.dir_offset = self.f.tell()
        raw = bytearray(self.f.read(self.count * DIR_ENTRY))
        if self.flag:
            if self.cipher == 3:
                decrypt3(raw)
            elif self.cipher == 4:
                decrypt4(raw)
        self.entries = []
        for i in range(self.count):
            e = raw[i * DIR_ENTRY:(i + 1) * DIR_ENTRY]
            name = e[:0x28].split(b"\0", 1)[0].decode("latin-1")
            a, b = struct.unpack_from("<II", e, 0x28)
            self.entries.append((name, a, b))

    def read(self, entry):
        """Raw (still type-encoded) bytes of a directory entry (name, offset, size)."""
        _, off, size = entry
        self.f.seek(off)
        return self.f.read(size)


def merged_entries(game_dir):
    """Like FUN_00485fd0: DATA.ALL first, then DA00..DA99.ALL; later files override same names."""
    files = [os.path.join(game_dir, "DATA.ALL")]
    for i in range(100):
        for cand in (f"DA{i:02d}.ALL", f"da{i:02d}.all"):
            p = os.path.join(game_dir, cand)
            if os.path.exists(p):
                files.append(p)
                break
    out = {}
    for p in files:
        a = AllFile(p)
        for e in a.entries:
            out[e[0].upper()] = (a, e)
    return out


def _safe_out(base, name):
    rel = name.replace("\\", "/").lstrip("/")
    dst = os.path.normpath(os.path.join(base, rel))
    if not dst.startswith(os.path.normpath(base) + os.sep):
        raise ValueError("unsafe entry name: " + name)
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    return dst


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 1
    cmd, path = argv[1], argv[2]
    if cmd == "list":
        a = AllFile(path)
        print(f"# {path}: cipher={a.cipher} flag={a.flag} count={a.count} dir@{a.dir_offset:#x}")
        for name, x, y in a.entries:
            print(f"{x:#10x} {y:#10x}  {name}")
    elif cmd == "extract":
        a = AllFile(path)
        for e in a.entries:
            open(_safe_out(argv[3], e[0]), "wb").write(a.read(e))
        print(f"extracted {len(a.entries)} entries")
    elif cmd == "extract-all":
        m = merged_entries(path)
        for name, (a, e) in sorted(m.items()):
            open(_safe_out(argv[3], e[0]), "wb").write(a.read(e))
        print(f"extracted {len(m)} entries (merged)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
