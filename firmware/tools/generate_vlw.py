#!/usr/bin/env python3
"""Generate an anti-aliased VLW font for M5GFX/LovyanGFX.

Covers ASCII + the full GB2312 charset (~6763 hanzi + CJK punctuation),
rasterised from a system TTF with PIL (8-bit grayscale anti-aliasing).

VLW format (all fields big-endian int32):
  header (24B): gCount, version, fontSizePt, 0, ascent, descent
  per glyph (28B, sorted by codepoint): unicode, height, width, xAdvance,
                                        dY(top above baseline), dX(left), 0
  then: concatenated glyph bitmaps (width*height bytes, 8-bit alpha)
"""
import struct
import sys
from PIL import Image, ImageDraw, ImageFont

FONT_PATH = "/System/Library/Fonts/STHeiti Medium.ttc"
PIXEL = 34
OUT = "data/font.vlw"


# Common punctuation/symbols NOT covered by Python's GB2312 codec that the
# UI uses (e.g. the middle dot "·").
EXTRAS = "·•‧・…—–“”‘’×÷°±©®§¥€←→↑↓★☆"


def build_charset():
    chars = set()
    for c in range(0x20, 0x7F):  # ASCII printable
        chars.add(chr(c))
    # full GB2312 (symbol rows A1-A9 + hanzi rows B0-F7)
    for hi in range(0xA1, 0xF8):
        for lo in range(0xA1, 0xFF):
            try:
                ch = bytes([hi, lo]).decode("gb2312")
            except UnicodeDecodeError:
                continue
            if ord(ch) <= 0xFFFF:
                chars.add(ch)
    for ch in EXTRAS:
        if ord(ch) <= 0xFFFF:
            chars.add(ch)
    return sorted(chars, key=ord)


def main():
    font = ImageFont.truetype(FONT_PATH, PIXEL, index=0)
    ascent, descent = font.getmetrics()
    pad = PIXEL
    canvas = Image.new("L", (PIXEL * 3, PIXEL * 3), 0)

    chars = build_charset()
    metrics = []   # (unicode, h, w, adv, dY, dX)
    bitmaps = []   # bytes

    for ch in chars:
        cp = ord(ch)
        canvas.paste(0, (0, 0, canvas.width, canvas.height))
        d = ImageDraw.Draw(canvas)
        d.text((pad, pad), ch, fill=255, font=font, anchor="la")
        baseline = pad + ascent
        bbox = canvas.getbbox()
        adv = min(255, max(0, round(font.getlength(ch))))
        if bbox is None:  # blank glyph (space)
            metrics.append((cp, 0, 0, adv, 0, 0))
            bitmaps.append(b"")
            continue
        l, t, r, b = bbox
        w, h = r - l, b - t
        if w > 255 or h > 255:
            # shouldn't happen at this size; skip pathological glyph
            continue
        dX = max(-128, min(127, l - pad))
        dY = baseline - t
        metrics.append((cp, h, w, adv, dY, dX))
        bitmaps.append(canvas.crop((l, t, r, b)).tobytes())

    g = len(metrics)
    out = bytearray()
    out += struct.pack(">6i", g, 11, PIXEL, 0, ascent, descent)
    for (cp, h, w, adv, dY, dX) in metrics:
        out += struct.pack(">7i", cp, h, w, adv, dY, dX, 0)
    for bmp in bitmaps:
        out += bmp

    with open(OUT, "wb") as f:
        f.write(out)
    print(f"glyphs={g}  size={len(out)/1024/1024:.2f} MB  px={PIXEL}  "
          f"ascent={ascent} descent={descent} -> {OUT}")


if __name__ == "__main__":
    sys.exit(main())
