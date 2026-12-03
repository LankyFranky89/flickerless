#!/usr/bin/env python3
"""Draws res/app.ico for Flickerless: a rounded tile with a jagged, flickering line that
settles into a calm, steady one. Needs Pillow. Run from the repository root:
python3 tools/make_icon.py
(Replaces the original VRR De-Flickerer icon; modified for Flickerless.)"""
import math
from PIL import Image, ImageDraw, ImageFilter

S = 1024  # draw large, downscale for smooth edges
TOP = (22, 120, 255)      # tile gradient, top
BOTTOM = (88, 40, 220)    # tile gradient, bottom
LINE = (255, 255, 255, 255)
SPARK = (255, 214, 92, 255)


def tile():
    """A rounded square with a vertical gradient, like a Windows 11 app icon."""
    grad = Image.new("RGBA", (S, S))
    px = grad.load()
    for y in range(S):
        t = y / (S - 1)
        c = tuple(int(TOP[i] * (1 - t) + BOTTOM[i] * t) for i in range(3)) + (255,)
        for x in range(S):
            px[x, y] = c
    mask = Image.new("L", (S, S), 0)
    ImageDraw.Draw(mask).rounded_rectangle((48, 48, S - 48, S - 48), radius=210, fill=255)
    out = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    out.paste(grad, (0, 0), mask)
    # a soft highlight across the top half
    shine = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(shine).ellipse((-200, -620, S + 200, 470), fill=(255, 255, 255, 38))
    shine_masked = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    shine_masked.paste(shine, (0, 0), mask)
    return Image.alpha_composite(out, shine_masked)


def draw():
    img = tile()
    d = ImageDraw.Draw(img)
    # the line: jagged on the left (flicker), flat on the right (steady)
    mid, left, right = 540, 190, S - 190
    points = []
    for x in range(left, right + 1, 3):
        t = (x - left) / (right - left)
        amp = 210 * max(0.0, 1 - t / 0.5) ** 1.4
        points.append((x, mid - amp * math.sin(t * 30)))
    glow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(glow).line(points, fill=(255, 255, 255, 120), width=120, joint="curve")
    img = Image.alpha_composite(img, glow.filter(ImageFilter.GaussianBlur(40)))
    d = ImageDraw.Draw(img)
    d.line(points, fill=LINE, width=64, joint="curve")
    for x, y in (points[0], points[-1]):
        d.ellipse((x - 32, y - 32, x + 32, y + 32), fill=LINE)
    # a small spark where the line comes to rest
    cx, cy = right - 10, mid - 205
    r = 70
    star = [(cx + (r if i % 2 == 0 else r * 0.32) * math.cos(math.pi / 4 * i - math.pi / 2),
             cy + (r if i % 2 == 0 else r * 0.32) * math.sin(math.pi / 4 * i - math.pi / 2)) for i in range(8)]
    d.polygon(star, fill=SPARK)
    return img


if __name__ == "__main__":
    icon = draw()
    sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
    icon.save("res/app.ico", sizes=[(s, s) for s in sizes])
    icon.resize((256, 256), Image.LANCZOS).save("res/icon-preview.png")
    print("wrote res/app.ico")
