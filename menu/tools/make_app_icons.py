"""Generate the launcher icons of the App Manager and of app slots (200x200).

icon_app_manager: four tiles on a dark disc, the last one a "+".
icon_app_slot:    one tile with a down arrow, used for apps installed into a slot.

They are stored as PAM; tools/asset_baker converts them to RGB565 when the menu is built.
Usage: uv run --with pillow python tools/make_app_icons.py
"""

from pathlib import Path

from PIL import Image, ImageDraw

from pam_icon import write_pam

HERE = Path(__file__).resolve().parent
OUT_DIR = HERE.parent / "main" / "assets" / "images"
SIZE = 200
SS = 4  # supersample for smooth edges
DISC = (24, 24, 28)
TILE = (120, 170, 255)
INK = (24, 24, 28)


def canvas():
    im = Image.new("RGB", (SIZE * SS, SIZE * SS), (0, 0, 0))
    d = ImageDraw.Draw(im)
    d.ellipse((0, 0, SIZE * SS - 1, SIZE * SS - 1), fill=DISC)
    return im, d


def s(v: float) -> float:
    return v * SS


def manager():
    im, d = canvas()
    tile, gap, r = 46, 12, 12
    x0 = y0 = 100 - tile - gap / 2
    for row in range(2):
        for col in range(2):
            x, y = x0 + col * (tile + gap), y0 + row * (tile + gap)
            if (row, col) == (1, 1):
                d.rounded_rectangle((s(x), s(y), s(x + tile), s(y + tile)), radius=s(r), outline=TILE, width=s(5))
                cx, cy, arm = x + tile / 2, y + tile / 2, 13
                d.line((s(cx - arm), s(cy), s(cx + arm), s(cy)), fill=TILE, width=s(6))
                d.line((s(cx), s(cy - arm), s(cx), s(cy + arm)), fill=TILE, width=s(6))
            else:
                d.rounded_rectangle((s(x), s(y), s(x + tile), s(y + tile)), radius=s(r), fill=TILE)
    return im


def slot():
    im, d = canvas()
    x, y, w = 50, 50, 100
    d.rounded_rectangle((s(x), s(y), s(x + w), s(y + w)), radius=s(26), fill=TILE)
    cx = 100
    d.line((s(cx), s(72), s(cx), s(118)), fill=INK, width=s(9))
    d.polygon([(s(cx - 20), s(104)), (s(cx + 20), s(104)), (s(cx), s(128))], fill=INK)
    d.line((s(74), s(134), s(126), s(134)), fill=INK, width=s(7))
    return im


def write(name: str, im: Image.Image) -> None:
    im = im.resize((SIZE, SIZE), Image.LANCZOS).quantize(colors=32, method=Image.Quantize.MEDIANCUT)
    write_pam(OUT_DIR / f"{name}.pam", im)


def main() -> None:
    write("icon_app_manager", manager())
    write("icon_app_slot", slot())


if __name__ == "__main__":
    main()
