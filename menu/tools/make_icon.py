"""Generate the launcher icons of the ota_1 apps (200x200 PAM images).

icon_avatar: two white rounded-rectangle eyes on a dark disc, the same proportions
as the voice app's idle screen (eye 78 x 118, corner radius 34, gap 150), placed
above the centre.
icon_mac_pad: a trackpad outline with a pointer arrow on a dark disc.
tools/asset_baker converts them to RGB565 when the menu is built.
Usage: uv run --with pillow python tools/make_icon.py
"""

from pathlib import Path

from PIL import Image, ImageDraw

from pam_icon import write_pam

HERE = Path(__file__).resolve().parent
IMAGES = HERE.parent / "main" / "assets" / "images"
SIZE = 200
SS = 4  # supersample for smooth edges


def disc() -> tuple[Image.Image, ImageDraw.ImageDraw]:
    im = Image.new("RGB", (SIZE * SS, SIZE * SS), (0, 0, 0))
    d = ImageDraw.Draw(im)
    d.ellipse((0, 0, SIZE * SS - 1, SIZE * SS - 1), fill=(24, 24, 28))
    return im, d


def eyes() -> Image.Image:
    im, d = disc()
    k = 0.40 * SS
    c, ey = SIZE * SS / 2, SIZE * SS * 0.40
    w, h, r, gap = 78 * k, 118 * k, 34 * k, 150 * k
    for side in (-1, 1):
        ex = c + side * gap / 2
        d.rounded_rectangle((ex - w / 2, ey - h / 2, ex + w / 2, ey + h / 2), radius=r, fill=(255, 255, 255))
    return im


def mac_pad() -> Image.Image:
    im, d = disc()
    s = SS
    # trackpad: a white rounded outline, slightly above the centre
    d.rounded_rectangle((52 * s, 46 * s, 148 * s, 126 * s), radius=14 * s, outline=(255, 255, 255), width=6 * s)
    # pointer arrow inside it
    x, y = 88 * s, 64 * s
    arrow = [(0, 0), (0, 40), (10, 31), (17, 46), (24, 43), (17, 28), (30, 28)]
    d.polygon([(x + ax * s, y + ay * s) for ax, ay in arrow], fill=(255, 255, 255))
    return im


def write(name: str, im: Image.Image) -> None:
    write_pam(IMAGES / f"{name}.pam", im.resize((SIZE, SIZE), Image.LANCZOS))


def main() -> None:
    write("icon_avatar", eyes())
    write("icon_mac_pad", mac_pad())


if __name__ == "__main__":
    main()
