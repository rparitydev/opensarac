#!/usr/bin/env python3
"""Convert SOUND\\*.RAW (8-bit unsigned mono PCM) to WAV.  Spec: docs/formats/sound.md

    tools/export_sounds.py out/raw/SOUND out/wav [rate=11025]
"""
import os
import sys
import wave


def main(src, dst, rate=11025):
    os.makedirs(dst, exist_ok=True)
    n = 0
    for fn in sorted(os.listdir(src)):
        if fn.upper().endswith(".RAW"):
            d = open(os.path.join(src, fn), "rb").read()
            with wave.open(os.path.join(dst, fn[:-4] + ".wav"), "wb") as w:
                w.setnchannels(1)
                w.setsampwidth(1)
                w.setframerate(rate)
                w.writeframes(d)
            n += 1
    print(f"exported {n} sounds at {rate} Hz")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], int(sys.argv[3]) if len(sys.argv) > 3 else 11025)
