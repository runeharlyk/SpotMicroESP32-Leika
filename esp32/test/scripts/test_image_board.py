"""The board an app image names, which the build checks (esp32/scripts/image_board.py): run with
uv run --with pytest pytest esp32/test/scripts
"""
import re
import struct
import sys
from pathlib import Path

import pytest

ESP32 = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ESP32 / "scripts"))
from image_board import board_of  # noqa: E402

OTA_IMAGE = (ESP32 / "include" / "ota_image.h").read_text(encoding="utf-8")


def firmware_magic() -> int:
    return int(re.search(r"BOARD_DESC_MAGIC = (0x[0-9A-F]+)", OTA_IMAGE)[1], 16)


def image(magic: int, name: bytes) -> bytes:
    return b"\xe9" + bytes(287) + struct.pack("<I28s", magic, name) + bytes(100)


def test_it_reads_the_board_where_the_robot_does():
    assert board_of(image(firmware_magic(), b"esp32-s3-n8r2")) == "esp32-s3-n8r2"


@pytest.mark.parametrize("unnamed", [image(0, b"esp32-s3-n8r2"), b"\xe9" + bytes(40)])
def test_an_image_the_linker_left_the_description_out_of_names_no_board(unnamed):
    assert board_of(unnamed) is None
