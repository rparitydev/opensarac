#!/usr/bin/env python3
"""Parser for compiled dialogs (*.DLG -> language letter + L$, e.g. German 'GL$').
Spec: docs/formats/dialogs.md. Reimplements SARAC.EXE FUN_00432780 (dialog tag loop) and the
binary branches (param_7 == 0) of the widget constructors.

    tools/dlgparse.py dump  'out/raw/DLG/LOGIN/ENTER.GL$'
    tools/dlgparse.py check out/raw
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from obparse import Reader  # noqa: E402

# Widget read specs (after the common 5-short header id,x,y,w,h of FUN_004333a0).
#   b=u8 h=i16 d=i32 s=name ; 'N' = u8 count stored for later ; 'L:x' = count * x
SPEC = {
    "a": ("button",        ""),                      # FUN_0055c1a0
    "b": ("text_button",   "bsbhhhbb"),              # FUN_0055c6e0
    "c": ("text_button2",  "bsbhhhbb"),              # FUN_0055d1d0 (= b)
    "d": ("list",          "Nbbbbbbbbbbhb L:s"),     # FUN_0055d490
    "e": ("text_lines",    "bbbhhN L:s"),                # FUN_0055e6c0
    "f": ("slider?",       "bhhhhhbbbbbhsss"),          # FUN_0055ef30
    "g": ("image_button",  "bbbbbbbbbbbs"),          # FUN_005604c0
    "h": ("image_button2", "bbbbbbbbbbbs"),          # FUN_00561180 (= g + FUN_00561270)
    # "i": FUN_005632d0 -> custom text_box() below
    "j": ("group?",        "hhhhhh"),                   # FUN_005671c0
    "k": ("k?",            "bbbbbbb"),               # FUN_00567c40
    "m": ("m?",            ""),                      # FUN_005684d0
    "n": ("bitmap",        "s"),                     # FUN_0055c3f0
    "p": ("text_fonts_button", "Nbbbbbbhbbbhbbbhhh L:s"),  # FUN_005687f0
    "q": ("q?",            "bbbbb"),                 # FUN_00569800
    "r": ("r?",            "bsbbhhbh"),              # FUN_00569ac0
    "s": ("list_s",        "Nbbbbbbbbbbhb L:s"),     # FUN_0056a620 (base d490)
    "t": ("list_t",        "Nbbbbbbbbbbhb L:s"),     # FUN_0056acd0 (base d490)
    "z": ("z?",            "hbhhbbbss"),             # FUN_0056b300
    "{": ("ime_edit",      "bbbbbbbbbbbs"),          # FUN_00561d50 (base 561180)
    "}": ("ime_edit2",     "bbbbbbbbbbbs"),
}


def read_spec(r, spec):
    vals, count = [], None
    for tok in spec.split():
        if tok.startswith("L:"):
            item = tok[2:]
            vals.append([read_spec(r, item) for _ in range(count or 0)])
            continue
        for c in tok:
            if c == "N":
                count = r.u8()
                vals.append(count)
            else:
                vals.append({"b": r.u8, "h": r.i16, "d": r.i32, "s": r.name}[c]())
    return vals if len(vals) != 1 or isinstance(vals[0], list) is False else vals


def header(r):
    return [r.i16() for _ in range(5)]


def parse(data, trace=False):
    r = Reader(data)
    items = []
    while not r.eof():
        t = r.u8()
        c = chr(t)
        pos = r.p - 1
        if t == 0:
            break
        if c == "Z":
            items.append(("dialog", header(r)))
        elif c == "[":
            items.append(("background", r.name(), r.u8(), r.u8()))
        elif c == "\\":
            items.append(("bg2", r.name(), r.i16()))
        elif c in "]_":
            items.append((c, r.i16()))
        elif c == "^":
            items.append(("^", r.name()))
        elif c in "`|":
            items.append((c,))
        elif c == "o":
            items.append(("o", r.u8()))
        elif c == "l":
            items.append(("label", r.name(), r.i16(), r.i16(), r.i16(), r.i16()))
        elif c == "X":
            items.append(("window", r.i16(), r.i16(), window_body(r)))
        elif c == "Y":
            items.append(("Y", y_body(r)))
        elif c == "j":
            items.append(("combo_box", header(r), combo_box(r)))
        elif c == "i":
            items.append(("text_box", header(r), text_box(r)))
        elif c in SPEC:
            kind, spec = SPEC[c]
            items.append((kind, header(r), read_spec(r, spec)))
        else:
            raise ValueError(f"unknown dialog tag {t:#x} ({c!r}) at {pos:#x}")
        if trace:
            print(f"{pos:#06x} {c!r} {items[-1]}")
    return items, len(data) - r.p


def text_box(r):  # FUN_005632d0: scrollable multi-line text
    v = read_spec(r, "bbbbbbbbbbbb")
    n_lines = r.i16()
    has_scroll = r.u8()
    v += [n_lines, has_scroll] + read_spec(r, "bbN L:h hhh")
    scroll = read_spec(r, SPEC["f"][1]) if has_scroll else None  # embedded FUN_0055ef30
    lines = [r.name() for _ in range(max(n_lines, 0))]
    return {"fields": v, "scroll": scroll, "lines": lines}


def combo_box(r):  # FUN_005671c0: label (g) + button (b) + drop-down text box (i)
    a = read_spec(r, "hhh")
    label = read_spec(r, SPEC["g"][1])
    b = read_spec(r, "hh")
    button = read_spec(r, SPEC["b"][1])
    c = r.i16()
    box = text_box(r)
    return {"dims": a + b + [c], "label": label, "button": button, "box": box}


def window_body(r):  # FUN_0056bb60 (binary branch)
    return read_spec(r, "hbssddbbbbbbbbbbs")


def y_body(r):  # FUN_0056c690 (binary branch) – **provisional**
    return read_spec(r, "bbbbh")


def main(argv):
    if argv[1] == "dump":
        d = open(argv[2], "rb").read()
        try:
            _, rest = parse(d, trace=True)
            print("trailing:", rest, d[len(d) - rest:][:32].hex(" "))
        except ValueError as e:
            print("ERROR", e)
            at = int(str(e).rsplit(" ", 1)[1], 16)
            print(d[max(0, at - 48):at + 32].hex(" "))
    elif argv[1] == "check":
        ok = bad = 0
        errs = {}
        for root, _, files in os.walk(argv[2]):
            for fn in files:
                p = os.path.join(root, fn)
                if not fn.upper().endswith("L$"):
                    continue
                d = open(p, "rb").read()
                if not d or d[0] != ord("Z"):
                    continue
                try:
                    _, rest = parse(d)
                    if rest and d[len(d) - rest:] != b"\0":
                        raise ValueError(f"trailing {rest}")
                    ok += 1
                except Exception as e:  # noqa: BLE001
                    bad += 1
                    errs.setdefault(str(e).split(" at ")[0], []).append(p)
        for e, ps in sorted(errs.items(), key=lambda kv: -len(kv[1])):
            print(f"{len(ps):4d}  {e}   e.g. {ps[0]}")
        print(f"ok={ok} bad={bad}")


if __name__ == "__main__":
    main(sys.argv)
