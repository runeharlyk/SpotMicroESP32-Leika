"""Builds the firmware's own C++ with the host compiler, as the firmware's host tests do.

Needs a C++20 compiler ($CXX, or g++; on Windows MSYS2's UCRT64 g++) and the nanopb headers, which
`uv run python ../esp32/scripts/compile_protos.py` generates.
"""
import os
import shutil
import subprocess
from pathlib import Path

REPO = Path(__file__).resolve().parents[3]
HOST_TESTS = REPO / "esp32" / "test" / "host"
NANOPB = REPO / "submodules" / "nanopb"
GENERATED = REPO / "esp32" / "src" / "platform_shared"
FIRMWARE_INCLUDES = (REPO / "esp32" / "include", REPO / "esp32" / "src")
MOTION = REPO / "esp32" / "src" / "motion.cpp"
NANOPB_SOURCES = [NANOPB / name for name in ("pb_common.c", "pb_encode.c", "pb_decode.c")]


def protocol(*names: str) -> list[Path]:
    return [GENERATED / f"{name}.pb.c" for name in names]


def compiler() -> str:
    name = os.environ.get("CXX", "g++")
    found = shutil.which(name)
    if found is None:
        raise RuntimeError(f"no host compiler {name!r}: the simulated robot runs the firmware's own motion code, "
                           "so install a C++20 g++ (on Windows MSYS2's UCRT64 g++) or set CXX to one")
    return found


def command(sources: list[Path], binary: Path, extra: list[str]) -> list[str]:
    """The compiler's command line, with the flags of esp32/test/host/test_host_programs.py. The firmware's headers come
    after the system's: its features.h would otherwise shadow the glibc <features.h> that <cmath> includes."""
    if not (GENERATED / "message.pb.h").exists():
        raise RuntimeError("no nanopb headers: run uv run python ../esp32/scripts/compile_protos.py first")
    return [compiler(), "-std=gnu++20", "-Ofast", "-DPB_ENABLE_MALLOC", *extra, f"-I{HOST_TESTS / 'stubs'}",
            f"-I{NANOPB}", *[f"-idirafter{path}" for path in FIRMWARE_INCLUDES], *map(str, sources), "-o", str(binary)]


def compile_firmware(sources: list[Path], binary: Path, extra: list[str]) -> None:
    line = command(sources, binary, extra)
    # MSYS2's g++ finds its own DLLs only on the PATH.
    path = os.pathsep.join([os.path.dirname(line[0]), os.environ.get("PATH", "")])
    subprocess.run(line, check=True, env={**os.environ, "PATH": path})
