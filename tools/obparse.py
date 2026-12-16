#!/usr/bin/env python3
"""Parser for compiled 3D objects (*.OB$). Spec: docs/formats/ob_objects.md.

Reimplements SARAC.EXE FUN_00469de0 (object tags), FUN_00469010 (geometry block 'B'),
FUN_0046afd0 (vertices), FUN_0046b4e0 (facet). Unknown semantics are kept as raw values.

    tools/obparse.py dump  out/raw/OBJECT/ESCAPE/ESCAPE.OB$
    tools/obparse.py check out/raw              # parse all OB$, report failures
    tools/obparse.py obj   out/raw/OBJECT/SARAC/YELLOW/SARAC.OB$ out/sarac.obj
"""
import os
import struct
import sys


class Reader:
    def __init__(self, d):
        self.d, self.p = d, 0

    def u8(self):
        v = self.d[self.p]
        self.p += 1
        return v

    def i16(self):
        v = struct.unpack_from("<h", self.d, self.p)[0]
        self.p += 2
        return v

    def u16(self):
        v = struct.unpack_from("<H", self.d, self.p)[0]
        self.p += 2
        return v

    def i32(self):
        v = struct.unpack_from("<i", self.d, self.p)[0]
        self.p += 4
        return v

    def name(self):
        n = self.u8()
        b = bytes((c ^ ((n + i) & 0xFF)) for i, c in enumerate(self.d[self.p:self.p + n]))
        self.p += n
        return b.decode("latin-1")

    def eof(self):
        return self.p >= len(self.d)


# Facet tags of the geometry block -> (prefix reader spec, facet-kind label)
#   'b' = u8, 'h' = i16 ; read BEFORE the common facet body.
FACET_TAGS = {
    0x1E: ("", "facet_1e"), 0x1F: ("", "facet_1f"), 0x20: ("", "facet_20"),
    0x21: ("", "facet_21"), 0x22: ("", "facet"), 0x25: ("b", "bitmap_25"),
    0x26: ("hhb", "bitmap_26"), 0x27: ("b", "bitmap_27"), 0x28: ("b", "bitmap_28"),
    0x2D: ("", "facet_2d"), 0x2E: ("", "facet_2e"), 0x2F: ("", "facet_2f"),
    0x30: ("b", "bitmap_30"), 0x31: ("bb", "bitmap_31"), 0x4A: ("b", "bitmap_4a"),
    0x4B: ("hhb", "bitmap_4b"), 0x4C: ("", "facet_4c"),
}
SIMPLE_TAGS = {  # tag -> payload spec (no facet)
    0x1B: "", 0x1C: "", 0x23: "", 0x24: "", 0x34: "", 0x36: "H", 0x37: "bhhh", 0x38: "",
    0x3A: "b", 0x3B: "b", 0x3C: "bbbhhh", 0x3D: "", 0x3E: "", 0x3F: "b", 0x47: "b",
    0x48: "b", 0x49: "b", 0x4D: "b", 0x84: "", 0x86: "", 0x87: "", 0x8D: "",
}


def read_spec(r, spec):
    out = []
    for c in spec:
        out.append({"b": r.u8, "h": r.i16, "H": r.u16}[c]())
    return out


class Obj:
    def __init__(self):
        self.textures = []
        self.points = []      # global, sequential (DAT_006396d4)
        self.blocks = []      # list of geometry blocks (nested sub-objects flattened, with depth)
        self.tags = []        # outer tags (raw)


def parse_facet(r, obj):
    has_color = r.u8()
    color = r.u16() if has_color else None  # 16-bit mode (DAT_005c4620 == 2)
    n = r.u8()
    big = len(obj.points) >= 0x100
    idx = [r.i16() if big else r.u8() for _ in range(n)]
    idx.reverse()  # original stores them back to front
    return {"color": color, "idx": idx}


def parse_geometry(r, obj, depth=0):
    blk = {"depth": depth, "facets": [], "tags": []}
    obj.blocks.append(blk)
    while True:
        t = r.u8()
        if t == 0x00 or t in (0x35, 0x39):
            return blk
        if t == 0x1D:
            n = r.i16()
            for _ in range(max(n, 0)):
                x = r.i16()
                if x == 0x7FFF:
                    x, y, z = r.i32(), r.i32(), r.i32()
                else:
                    y, z = r.i16(), r.i16()
                obj.points.append((x, y, z))
        elif t in FACET_TAGS:
            spec, kind = FACET_TAGS[t]
            pre = read_spec(r, spec)
            f = parse_facet(r, obj)
            f["kind"], f["tag"], f["pre"] = kind, t, pre
            blk["facets"].append(f)
        elif t == 0x33:
            parse_geometry(r, obj, depth + 1)
        elif t == 0x46:  # explicit texture coords for last facet
            n = r.u8()
            uv = [(r.u8(), r.i16(), r.i16()) for _ in range(n)]
            if blk["facets"]:
                blk["facets"][-1]["uv"] = uv
        elif t == 0x88:
            a = r.u8()
            n = r.u8()
            blk["tags"].append((t, a, [r.i16() for _ in range(n)]))
        elif t in SIMPLE_TAGS:
            blk["tags"].append((t, read_spec(r, SIMPLE_TAGS[t])))
        else:
            raise ValueError(f"unknown geometry tag {t:#x} at {r.p - 1:#x}")


def parse(data):
    r = Reader(data)
    obj = Obj()
    n = r.u8()
    obj.textures = [r.name() for _ in range(n)]
    while True:
        t = r.u8()
        if t == 0x00:
            break
        if t == 0x42:  # 'B'
            parse_geometry(r, obj)
        elif t == 0x85:
            obj.tags.append((t, r.name(), r.u8()))
        elif t == 0x89:
            obj.tags.append((t, (r.i16(), r.i16(), r.i16())))
        elif t == 0x8A:
            obj.tags.append((t, r.i16()))
        else:
            spec = {0x1A: "", 0x3C: "bbbhhh", 0x40: "b", 0x41: "b", 0x43: "bbhh",
                    0x44: "bbb", 0x8E: "bbhhhh", 0x8F: "b", 0x90: ""}.get(t)
            if spec is None:
                raise ValueError(f"unknown object tag {t:#x} at {r.p - 1:#x}")
            obj.tags.append((t, read_spec(r, spec)))
    obj.trailing = len(data) - r.p
    return obj


def to_obj(obj, path):
    with open(path, "w") as f:
        f.write("# converted by tools/obparse.py\n")
        for x, y, z in obj.points:
            f.write(f"v {x} {y} {-z}\n")
        for bi, b in enumerate(obj.blocks):
            f.write(f"g block{bi}_d{b['depth']}\n")
            for fc in b["facets"]:
                if len(fc["idx"]) >= 3:
                    f.write("f " + " ".join(str(i + 1) for i in fc["idx"]) + "\n")


def main(argv):
    cmd = argv[1]
    if cmd == "dump":
        o = parse(open(argv[2], "rb").read())
        print("textures:", o.textures)
        print("points:", len(o.points), "trailing bytes:", o.trailing)
        print("outer tags:", o.tags)
        for i, b in enumerate(o.blocks):
            print(f"block {i} depth={b['depth']} facets={len(b['facets'])} tags={b['tags'][:8]}")
            for fc in b["facets"][:5]:
                print("   ", fc)
    elif cmd == "check":
        ok = bad = 0
        for root, _, files in os.walk(argv[2]):
            for fn in files:
                if fn.upper().endswith(".OB$"):
                    p = os.path.join(root, fn)
                    try:
                        o = parse(open(p, "rb").read())
                        if o.trailing:
                            print(f"TRAIL {o.trailing:5d} {p}")
                            bad += 1
                        else:
                            ok += 1
                    except Exception as e:  # noqa: BLE001
                        print(f"FAIL {p}: {e}")
                        bad += 1
        print(f"ok={ok} bad={bad}")
    elif cmd == "obj":
        to_obj(parse(open(argv[2], "rb").read()), argv[3])


if __name__ == "__main__":
    main(sys.argv)
