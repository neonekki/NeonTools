"""Builds res/PicoShot.ico and res/PicoShot-small.ico from res/icon/logo.png (needs Pillow).

PicoShot.ico (16 to 256 px, about 66 KB) goes into PicoShotd.exe, the program users see in
Task Manager and Startup apps. PicoShot-small.ico (16 to 48 px, about 9 KB) goes into
PicoShot.exe, which shows no taskbar button, to keep that exe small.

16, 24 and 32 px have no background: white corner brackets (the capture frame) around
the white S mark, redrawn for the size because the glass tile turns into a black square
there. A soft dark outline keeps them visible on light taskbars.
48, 64 and 256 px show the full logo, transparent outside its rounded square.
Every entry is stored as PNG, which Windows reads since Vista.

    python res/icon/make_icon.py
"""
import io
import os
import struct
from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
FRAME = (65, 69, 1188, 1160)     # the glass square in logo.png, right and bottom exclusive
FRAME_RADIUS = 205
MARK_CENTER, MARK_HALF = (632, 602), 280   # square around the S mark


def rounded_mask(w, h, r, inset=0.0, ss=4):
    m = Image.new("L", (w * ss, h * ss), 0)
    ImageDraw.Draw(m).rounded_rectangle(
        [inset * ss, inset * ss, w * ss - 1 - inset * ss, h * ss - 1 - inset * ss],
        radius=max(0.0, r - inset) * ss, fill=255)
    return m.resize((w, h), Image.LANCZOS)


def full_logo(src):
    f = src.crop(FRAME)
    f.putalpha(rounded_mask(f.width, f.height, FRAME_RADIUS))
    side = max(f.size)
    sq = Image.new("RGBA", (side, side), (0, 0, 0, 0))
    sq.paste(f, ((side - f.width) // 2, (side - f.height) // 2))
    return sq


def small_mark(src, n, ss=8):
    """Brackets plus S mark in white on transparent, with a soft dark outline."""
    w = n * ss
    alpha = Image.new("L", (w, w), 0)
    d = ImageDraw.Draw(alpha)
    sw = max(1.6, n / 11) * ss          # bracket line width
    k = w * 0.20                        # bracket arm length
    lo, hi = sw / 2, w - sw / 2
    for x, y, dx, dy in ((lo, lo, 1, 1), (hi, lo, -1, 1), (lo, hi, 1, -1), (hi, hi, -1, -1)):
        d.line([(x, y + dy * k), (x, y)], fill=255, width=int(sw))
        d.line([(x, y), (x + dx * k, y)], fill=255, width=int(sw))
        for px, py in ((x, y + dy * k), (x + dx * k, y), (x, y)):   # round ends and corner
            d.ellipse([px - sw / 2, py - sw / 2, px + sw / 2, py + sw / 2], fill=255)
    cx, cy = MARK_CENTER
    mark = src.crop((cx - MARK_HALF, cy - MARK_HALF, cx + MARK_HALF, cy + MARK_HALF)).convert("L")
    m = int(w * 0.60)
    mark = mark.resize((m, m), Image.LANCZOS).point(lambda v: max(0, min(255, (v - 40) * 255 // 215)))
    alpha.paste(255, ((w - m) // 2, (w - m) // 2), mark)
    a = alpha.resize((n, n), Image.LANCZOS)
    out = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    out.putalpha(a.filter(ImageFilter.MaxFilter(3)).point(lambda v: v * 140 // 255))
    white = Image.new("RGBA", (n, n), (255, 255, 255, 255))
    white.putalpha(a)
    return Image.alpha_composite(out, white)


def write_ico(path, images):
    blobs = []
    for im in images:
        b = io.BytesIO()
        im.save(b, "PNG", optimize=True)
        blobs.append(b.getvalue())
    out = struct.pack("<HHH", 0, 1, len(images))
    offset = 6 + 16 * len(images)
    for im, blob in zip(images, blobs):
        dim = 0 if im.width >= 256 else im.width
        out += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(blob), offset)
        offset += len(blob)
    with open(path, "wb") as f:
        f.write(out + b"".join(blobs))


def main():
    src = Image.open(os.path.join(HERE, "logo.png")).convert("RGBA")
    full = full_logo(src)
    images = [small_mark(src, n) for n in (16, 24, 32)]
    images += [full.resize((n, n), Image.LANCZOS) for n in (48, 64, 256)]
    write_ico(os.path.join(HERE, "..", "PicoShot.ico"), images)
    write_ico(os.path.join(HERE, "..", "PicoShot-small.ico"), images[:4])


if __name__ == "__main__":
    main()
