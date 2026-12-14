"""Write a Pillow image as an 8-bit RGB PAM, the format of main/assets/images.

tools/asset_baker/bake_image.py turns the file into an RGB565 header at build time.
"""

from pathlib import Path

from PIL import Image


def write_pam(out: Path, im: Image.Image) -> None:
    im = im.convert("RGB")
    header = f"P7\nWIDTH {im.width}\nHEIGHT {im.height}\nDEPTH 3\nMAXVAL 255\nTUPLTYPE RGB\nENDHDR\n"
    out.write_bytes(header.encode("ascii") + im.tobytes())
    print(f"wrote {out}")
