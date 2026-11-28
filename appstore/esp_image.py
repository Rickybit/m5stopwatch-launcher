"""Reads the header of an ESP32-S3 app image (the firmware.bin that PlatformIO builds).

Layout (ESP-IDF "app image format"): a 24-byte image header, segments of
(8-byte header + data), a checksum byte padded to 16 bytes and, when the header
says so, a SHA-256 of everything before it. The first segment starts with
esp_app_desc_t, which holds the project name, version and build time.
"""

import hashlib
import struct
from dataclasses import dataclass

IMAGE_MAGIC = 0xE9
APP_DESC_MAGIC = 0xABCD5432
CHIP_ID_ESP32S3 = 9


class ImageError(ValueError):
    pass


@dataclass
class AppImage:
    size: int
    sha256: str  # SHA-256 of the whole file, checked by the watch while it downloads
    digest: str  # SHA-256 appended to the image; esp_partition_get_sha256() returns it
    project: str
    version: str
    built: str
    idf: str


def _cstr(raw: bytes) -> str:
    return raw.split(b"\0", 1)[0].decode("utf-8", "replace")


def parse(data: bytes) -> AppImage:
    if len(data) < 24 + 8 + 256 or data[0] != IMAGE_MAGIC:
        raise ImageError("not an ESP app image (bad magic byte)")
    segments = data[1]
    chip_id = struct.unpack_from("<H", data, 12)[0]
    if chip_id != CHIP_ID_ESP32S3:
        raise ImageError(f"image is for chip id {chip_id}, not ESP32-S3 ({CHIP_ID_ESP32S3})")
    hash_appended = data[23] == 1

    off = 24
    for _ in range(segments):
        if off + 8 > len(data):
            raise ImageError("image is truncated (segment header)")
        length = struct.unpack_from("<I", data, off + 4)[0]
        off += 8 + length
    end = (off + 1 + 15) // 16 * 16  # checksum byte, padded to 16
    if hash_appended:
        if end + 32 != len(data):
            raise ImageError(f"image length {len(data)} does not match its segments ({end + 32})")
        digest = data[end:end + 32]
        if hashlib.sha256(data[:end]).digest() != digest:
            raise ImageError("appended SHA-256 does not match the image (corrupt file)")
    else:
        raise ImageError("image has no appended SHA-256 (build with the default ESP-IDF settings)")

    desc = 24 + 8
    magic = struct.unpack_from("<I", data, desc)[0]
    if magic != APP_DESC_MAGIC:
        raise ImageError("first segment has no esp_app_desc_t")
    return AppImage(
        size=len(data),
        sha256=hashlib.sha256(data).hexdigest(),
        digest=digest.hex(),
        version=_cstr(data[desc + 16:desc + 48]),
        project=_cstr(data[desc + 48:desc + 80]),
        built=f"{_cstr(data[desc + 96:desc + 112])} {_cstr(data[desc + 80:desc + 96])}",
        idf=_cstr(data[desc + 112:desc + 144]),
    )
