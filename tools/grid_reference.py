#!/usr/bin/env python3
"""Render a reference floor with a labelled 50px pixel grid for digitizing."""
import os, sys
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
def main(argv):
    floor = argv[1] if len(argv) > 1 else "3F"
    scale = int(argv[2]) if len(argv) > 2 else 1
    src = os.path.join(ROOT, "reference", f"floor_{floor}.png")
    img = Image.open(src).convert("RGB")
    if scale != 1:
        img = img.resize((img.width * scale, img.height * scale), Image.LANCZOS)
    d = ImageDraw.Draw(img, "RGBA")
    try:
        font = ImageFont.truetype(os.path.join(ROOT, "assets", "fonts", "ui.ttf"), 11 * scale)
    except OSError:
        font = ImageFont.load_default()
    for x in range(0, 2560, 50):
        X = x * scale
        major = (x % 200 == 0)
        d.line([(X, 0), (X, img.height)], fill=(40, 70, 120, 150 if major else 70), width=1)
        if major:
            d.text((X + 2, 2), str(x), fill=(255, 255, 90, 255), font=font)
    for y in range(0, 1408, 50):
        Y = y * scale
        major = (y % 200 == 0)
        d.line([(0, Y), (img.width, Y)], fill=(40, 70, 120, 150 if major else 70), width=1)
        if major:
            d.text((2, Y + 1), str(y), fill=(255, 255, 90, 255), font=font)
    out_dir = os.path.join(ROOT, "build", "audit")
    os.makedirs(out_dir, exist_ok=True)
    out = os.path.join(out_dir, f"grid_{floor}.png")
    img.save(out)
    print(out)

if __name__ == "__main__":
    main(sys.argv)
