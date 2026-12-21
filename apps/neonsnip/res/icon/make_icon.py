"""Builds the NeonTools icon: res/ (NeonTools.ico 16 to 256 px, NeonTools-small.ico 16 to 48 px), res/icon/
(neontools.svg, logo.png), and the copies in NeonStart's res/ and docs/images/.

A neon N, cyan to magenta, on a pure black (#000000) rounded tile, so an OLED screen turns the background off.
A dark gray rim keeps the tile's edge visible on a black taskbar. Up to 48 px the N is thicker and has no glow.

    python make_icon.py      (needs Pillow)
"""
import os
import shutil
from PIL import Image, ImageChops, ImageDraw, ImageFilter

S = 1024
TILE, TILE_R, RIM_W = (32, 32, 992, 992), 220, 10
RIM = (44, 44, 50)
CYAN, MAGENTA = (0, 229, 255), (255, 46, 196)
N = [(322, 724), (322, 300), (702, 724), (702, 300)]
SMALL = 48                      # sizes up to this use the thick N


def stroke(width):
    m = Image.new("L", (S * 2, S * 2), 0)
    d = ImageDraw.Draw(m)
    pts, r = [(x * 2, y * 2) for x, y in N], width
    d.line(pts, fill=255, width=width * 2)
    for x, y in pts:
        d.ellipse([x - r, y - r, x + r, y + r], fill=255)
    return m.resize((S, S), Image.LANCZOS)


def master(small):
    mask = Image.new("L", (S * 2, S * 2), 0)
    ImageDraw.Draw(mask).rounded_rectangle([v * 2 for v in TILE], TILE_R * 2, fill=255)
    mask = mask.resize((S, S), Image.LANCZOS)
    rgb = Image.new("RGB", (S, S), (0, 0, 0))
    ImageDraw.Draw(rgb).rounded_rectangle(TILE, TILE_R, outline=RIM, width=RIM_W * (4 if small else 1))
    x0, x1 = N[0][0], N[2][0]
    ramp = Image.new("RGB", (S, 1))
    for x in range(S):
        t = min(max((x - x0) / (x1 - x0), 0), 1)
        ramp.putpixel((x, 0), tuple(round(a + (b - a) * t) for a, b in zip(CYAN, MAGENTA)))
    color = ramp.resize((S, S))
    if small:
        rgb.paste(color, (0, 0), stroke(136))
    else:
        tube = stroke(84)
        for radius, gain in ((70, 0.55), (26, 0.6)):
            glow = tube.filter(ImageFilter.GaussianBlur(radius)).point(lambda v, g=gain: int(v * g))
            rgb = ImageChops.screen(rgb, Image.composite(color, Image.new("RGB", (S, S)), glow))
        rgb.paste(color, (0, 0), tube)
        rgb.paste((255, 255, 255), (0, 0), stroke(22).filter(ImageFilter.GaussianBlur(5)))   # the lit core
    out = rgb.convert("RGBA")
    out.putalpha(mask)
    return out


def svg():
    hexa = lambda c: "#%02x%02x%02x" % c
    d = "M" + "L".join(f"{x} {y}" for x, y in N)
    x, y, x1, y1 = TILE
    return f'''<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {S} {S}" fill="none" stroke-linecap="round" stroke-linejoin="round">
<defs>
<linearGradient id="g" gradientUnits="userSpaceOnUse" x1="{N[0][0]}" y1="0" x2="{N[2][0]}" y2="0"><stop stop-color="{hexa(CYAN)}"/><stop offset="1" stop-color="{hexa(MAGENTA)}"/></linearGradient>
<filter id="b" filterUnits="userSpaceOnUse" x="0" y="0" width="{S}" height="{S}"><feGaussianBlur stdDeviation="40"/></filter>
</defs>
<rect x="{x + 5}" y="{y + 5}" width="{x1 - x - 10}" height="{y1 - y - 10}" rx="{TILE_R - 5}" fill="#000" stroke="{hexa(RIM)}" stroke-width="{RIM_W}"/>
<path d="{d}" stroke="url(#g)" stroke-width="84" opacity=".8" filter="url(#b)"/>
<path d="{d}" stroke="url(#g)" stroke-width="84"/>
<path d="{d}" stroke="#fff" stroke-width="22"/>
</svg>
'''


def save_ico(path, sizes, big, small):
    frames = [(small if s <= SMALL else big).resize((s, s), Image.LANCZOS) for s in sizes]
    frames[-1].save(path, sizes=[(s, s) for s in sizes], append_images=frames[:-1])


if __name__ == "__main__":
    here = os.path.dirname(os.path.abspath(__file__))
    res, root = os.path.dirname(here), os.path.abspath(os.path.join(here, "..", "..", "..", ".."))
    big, small = master(False), master(True)
    ico = os.path.join(res, "NeonTools.ico")
    save_ico(ico, (16, 20, 24, 32, 40, 48, 64, 128, 256), big, small)
    save_ico(os.path.join(res, "NeonTools-small.ico"), (16, 24, 32, 48), big, small)
    big.save(os.path.join(here, "logo.png"))
    with open(os.path.join(here, "neontools.svg"), "w", encoding="utf-8", newline="\n") as f:
        f.write(svg())
    shutil.copy(ico, os.path.join(root, "apps", "neonstart", "src", "Src", "NeonStart", "res", "NeonTools.ico"))
    shutil.copy(os.path.join(here, "logo.png"), os.path.join(root, "docs", "images", "neontools.png"))
    print("ok")
