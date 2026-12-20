"""Builds the Pico icon into res/ (Pico.ico 16 to 256 px, Pico-small.ico 16 to 48 px) and res/icon/ (pico.svg, logo.png).

A white lowercase p (stem plus ring) and one cyan dot on a dark rounded tile. The dot is
the "pico". Every size uses the full tile, which stays readable on light and dark taskbars.

    python make_icon.py
"""
import os
import sys
from PIL import Image, ImageDraw

S = 1024
TILE = (40, 40, 984, 984)
TILE_R = 215
TOP, BOT = (24, 30, 60), (49, 46, 129)          # tile gradient, top-left to bottom-right
WHITE, DOT = (255, 255, 255), (34, 211, 238)
RING = ((560, 430), 230, 110)                   # center, outer radius, inner radius
STEM = (330, 228, 450, 830, 60)                 # x0, y0, x1, y1, corner radius
DOTC = ((790, 770), 62)


def master(scale=2):
    n = S * scale
    k = lambda v: int(v * scale)
    grad = Image.new("RGB", (n, n))
    px = grad.load()
    for y in range(n):
        for x in range(n):
            t = (x + y) / (2 * n)
            px[x, y] = tuple(int(TOP[i] + (BOT[i] - TOP[i]) * t) for i in range(3))
    mask = Image.new("L", (n, n), 0)
    ImageDraw.Draw(mask).rounded_rectangle([k(v) for v in TILE], k(TILE_R), fill=255)
    img = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    img.paste(grad, (0, 0), mask)
    glyph = Image.new("L", (n, n), 0)
    g = ImageDraw.Draw(glyph)
    (cx, cy), ro, ri = RING
    g.ellipse([k(cx - ro), k(cy - ro), k(cx + ro), k(cy + ro)], fill=255)
    x0, y0, x1, y1, r = STEM
    g.rounded_rectangle([k(x0), k(y0), k(x1), k(y1)], k(r), fill=255, corners=(True, False, True, True))
    g.ellipse([k(cx - ri), k(cy - ri), k(cx + ri), k(cy + ri)], fill=0)
    img.paste(Image.new("RGBA", (n, n), WHITE + (255,)), (0, 0), glyph)
    d = ImageDraw.Draw(img)
    (dx, dy), dr = DOTC
    d.ellipse([k(dx - dr), k(dy - dr), k(dx + dr), k(dy + dr)], fill=DOT)
    return img.resize((S, S), Image.LANCZOS)


def svg():
    (cx, cy), ro, ri = RING
    x0, y0, x1, y1, r = STEM
    (dx, dy), dr = DOTC
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {S} {S}">
<defs><linearGradient id="g" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="rgb{TOP}"/><stop offset="1" stop-color="rgb{BOT}"/></linearGradient></defs>
<rect x="{TILE[0]}" y="{TILE[1]}" width="{TILE[2]-TILE[0]}" height="{TILE[3]-TILE[1]}" rx="{TILE_R}" fill="url(#g)"/>
<path fill="#fff" fill-rule="evenodd" d="M{cx-ro} {cy}a{ro} {ro} 0 1 0 {2*ro} 0a{ro} {ro} 0 1 0 {-2*ro} 0zM{cx-ri} {cy}a{ri} {ri} 0 1 1 {2*ri} 0a{ri} {ri} 0 1 1 {-2*ri} 0z"/>
<rect x="{x0}" y="{y0}" width="{x1-x0}" height="{y1-y0}" rx="{r}" fill="#fff"/>
<circle cx="{dx}" cy="{dy}" r="{dr}" fill="rgb{DOT}"/>
</svg>
'''


if __name__ == "__main__":
    here = os.path.dirname(os.path.abspath(__file__))
    out = os.path.dirname(here)
    m = master()
    m.save(os.path.join(here, "logo.png"))
    m.save(os.path.join(out, "Pico.ico"), sizes=[(s, s) for s in (16, 24, 32, 48, 64, 128, 256)])
    m.save(os.path.join(out, "Pico-small.ico"), sizes=[(s, s) for s in (16, 24, 32, 48)])
    with open(os.path.join(here, "pico.svg"), "w", encoding="utf-8") as f:
        f.write(svg())
    print("ok")


