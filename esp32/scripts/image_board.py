"""Reads the board an ESP-IDF app image names, where the robot reads it before it takes an update (ota_image.h)."""
import struct

BOARD_DESCRIPTION_OFFSET = 24 + 8 + 256  # the image header, the first segment's header and esp_app_desc_t
MAGIC = 0x44424B4C


def board_of(image: bytes) -> str | None:
    if len(image) < BOARD_DESCRIPTION_OFFSET + 32:
        return None
    magic, name = struct.unpack_from("<I28s", image, BOARD_DESCRIPTION_OFFSET)
    return name.split(b"\0", 1)[0].decode() if magic == MAGIC else None
