"""Builds res/PicoShot.ico and res/PicoShot-small.ico from res/icon/logo.png (needs Pillow).

PicoShot.ico (16 to 256 px, about 66 KB) goes into PicoShotd.exe, the program users see in
Task Manager and Startup apps. PicoShot-small.ico (16 to 48 px, about 9 KB) goes into
PicoShot.exe, which shows no taskbar button, to keep that exe small.

16, 24 and 32 px show the S mark alone on a black rounded square with a grey edge,
because the corner brackets and glass edge blur together at those sizes.
48, 64 and 256 px show the full logo, transparent outside its rounded square.
Every entry is stored as PNG, which Windows reads since Vista.

    python res/icon/make_icon.py
"""
import io
import os
import struct
from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
FRAME = (65, 69, 1188, 1160)     # the glass square in logo.png, right and bottom exclusive
FRAME_RADIUS = 205
MARK_CENTER, MARK_HALF = (631, 602), 345   # square around the S mark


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


def small_mark(src, n):
    cx, cy = MARK_CENTER
    mark = src.crop((cx - MARK_HALF, cy - MARK_HALF, cx + MARK_HALF, cy + MARK_HALF)).convert("RGB")
    img = mark.resize((n, n), Image.LANCZOS).convert("RGBA")
    r = n * 0.24
    out = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    out.paste(Image.new("RGBA", (n, n), (0x4A, 0x4A, 0x50, 255)), (0, 0), rounded_mask(n, n, r))
    out.paste(img, (0, 0), rounded_mask(n, n, r, inset=1.0))
    return out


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
