#!/usr/bin/env python3
"""Render plain terminal text (no ANSI) into a dark PNG screenshot."""
from __future__ import annotations

import argparse
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("outfile")
    ap.add_argument("--title", default="quicftpclient")
    ap.add_argument("--cols", type=int, default=88)
    args = ap.parse_args()
    text = sys.stdin.read().replace("\r\n", "\n").replace("\r", "\n")
    lines = text.split("\n")
    while lines and lines[-1] == "":
        lines.pop()

    try:
        font = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf", 15)
        title_font = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf", 13)
    except OSError:
        font = ImageFont.load_default()
        title_font = font

    pad_x, pad_y = 18, 16
    line_h = 22
    title_h = 36
    width = pad_x * 2 + args.cols * 9
    height = title_h + pad_y * 2 + max(1, len(lines)) * line_h + 8

    bg = (18, 20, 24)
    title_bg = (28, 31, 38)
    fg = (220, 223, 228)
    accent = (88, 166, 255)
    muted = (110, 118, 129)

    img = Image.new("RGB", (width, height), bg)
    draw = ImageDraw.Draw(img)
    draw.rectangle([0, 0, width, title_h], fill=title_bg)
    # traffic lights
    for i, c in enumerate([(255, 95, 86), (255, 189, 46), (39, 201, 63)]):
        draw.ellipse([12 + i * 16, 12, 22 + i * 16, 22], fill=c)
    draw.text((70, 10), args.title, fill=muted, font=title_font)

    y = title_h + pad_y
    for line in lines:
        # prompt highlighting
        if line.startswith("$ "):
            draw.text((pad_x, y), "$", fill=accent, font=font)
            draw.text((pad_x + 12, y), line[1:], fill=fg, font=font)
        else:
            draw.text((pad_x, y), line[: args.cols], fill=fg, font=font)
        y += line_h

    Path(args.outfile).parent.mkdir(parents=True, exist_ok=True)
    img.save(args.outfile, "PNG")
    print(args.outfile)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
