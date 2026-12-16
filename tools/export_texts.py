#!/usr/bin/env python3
"""Decrypt text-derived '$' files (all '*$' except OB$/RS$) into readable .txt.

Format after decryption (FUN_00578370): sequence of lines, each = u8 length + bytes
(no newline). Encoding mostly cp1252; Japanese fields are Shift-JIS (kept as raw bytes
-> decoded with cp1252 'replace' would garble them, so we decode per line: try cp1252 for
ASCII-only, else shift_jis, else latin-1).

    tools/export_texts.py out/raw out/txt
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from allx import key  # noqa: E402
from codecs_sarac import decrypt_bfile  # noqa: E402

SKIP = {"OB$", "RS$"}


def split_lines(d):
    p, out = 0, []
    while p < len(d):
        n = d[p]
        out.append(d[p + 1:p + 1 + n])
        p += 1 + n
    return out


def dec(b):
    if all(c < 0x80 for c in b):
        return b.decode("ascii")
    for enc in ("cp1252",):
        try:
            s = b.decode(enc)
            if not any(0x80 <= c < 0xA0 for c in b):
                return s
        except UnicodeDecodeError:
            pass
    try:
        return b.decode("shift_jis")
    except UnicodeDecodeError:
        return b.decode("latin-1")


def main(src, dst):
    k = key()
    n = 0
    for root, _, files in os.walk(src):
        for fn in files:
            ext = fn.rsplit(".", 1)[-1].upper()
            if not ext.endswith("$") or ext in SKIP:
                continue
            p = os.path.join(root, fn)
            raw = open(p, "rb").read()
            if ext.endswith("L$") and raw[:1] == b"Z":
                continue  # compiled dialog (binary, not encrypted) -> tools/dlgparse.py
            d = decrypt_bfile(raw, k)
            out = os.path.join(dst, os.path.relpath(p, src)).replace("$", "_") + ".txt"
            os.makedirs(os.path.dirname(out), exist_ok=True)
            with open(out, "w", encoding="utf-8") as f:
                for line in split_lines(d):
                    f.write(dec(line).rstrip("\r\n") + "\n")
            n += 1
    print(f"exported {n} files")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
