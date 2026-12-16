#!/usr/bin/env python3
"""Quick flat-shaded preview of an OB$ object as PNG (validation tool).

    tools/render_ob.py out/raw/OBJECT/SARAC/YELLOW/SARAC.OB$ out/sarac.png [yaw_deg] [pitch_deg]
"""
import math
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from obparse import parse  # noqa: E402
from imgio import rgb565_to_rgb, write_png  # noqa: E402


def render(o, W=480, H=360, yaw=35, pitch=25):
    cy, sy = math.cos(math.radians(yaw)), math.sin(math.radians(yaw))
    cp, sp = math.cos(math.radians(pitch)), math.sin(math.radians(pitch))
    pts = []
    for x, y, z in o.points:
        x, z = x * cy - z * sy, x * sy + z * cy
        y, z = y * cp - z * sp, y * sp + z * cp
        pts.append((x, y, z))
    xs = [p[0] for p in pts]; ys = [p[1] for p in pts]
    s = 0.9 * min(W / (max(xs) - min(xs) + 1), H / (max(ys) - min(ys) + 1))
    cx, cyy = (max(xs) + min(xs)) / 2, (max(ys) + min(ys)) / 2
    scr = [((p[0] - cx) * s + W / 2, H / 2 - (p[1] - cyy) * s, p[2]) for p in pts]
    img = [[(20, 30, 40)] * W for _ in range(H)]
    faces = []
    for b in o.blocks:
        for f in b["facets"]:
            if len(f["idx"]) < 3 or max(f["idx"]) >= len(pts):
                continue
            P = [pts[i] for i in f["idx"]]
            ux, uy, uz = (P[1][k] - P[0][k] for k in range(3))
            vx, vy, vz = (P[2][k] - P[0][k] for k in range(3))
            nx, ny, nz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
            ln = math.sqrt(nx * nx + ny * ny + nz * nz) or 1
            light = abs(nx * 0.3 + ny * 0.8 - nz * 0.5) / ln
            base = rgb565_to_rgb(f["color"]) if f["color"] else (170, 170, 160)
            col = tuple(min(255, int(c * (0.35 + 0.65 * light))) for c in base)
            depth = sum(p[2] for p in P) / len(P)
            faces.append((depth, [scr[i] for i in f["idx"]], col))
    faces.sort(key=lambda t: -t[0])
    for _, poly, col in faces:
        miny = max(0, int(min(p[1] for p in poly))); maxy = min(H - 1, int(max(p[1] for p in poly)))
        for y in range(miny, maxy + 1):
            xsx = []
            for i in range(len(poly)):
                (x1, y1, _), (x2, y2, _) = poly[i], poly[(i + 1) % len(poly)]
                if (y1 <= y + .5 < y2) or (y2 <= y + .5 < y1):
                    xsx.append(x1 + (y + .5 - y1) * (x2 - x1) / (y2 - y1))
            xsx.sort()
            for a, bb in zip(xsx[::2], xsx[1::2]):
                for x in range(max(0, int(a)), min(W, int(bb) + 1)):
                    img[y][x] = col
    return W, H, [bytes(c for px in row for c in (*px, 255)) for row in img]


if __name__ == "__main__":
    o = parse(open(sys.argv[1], "rb").read())
    yaw = float(sys.argv[3]) if len(sys.argv) > 3 else 35
    pitch = float(sys.argv[4]) if len(sys.argv) > 4 else 25
    W, H, rows = render(o, yaw=yaw, pitch=pitch)
    write_png(sys.argv[2], W, H, rows)
