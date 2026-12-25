"""The control path stays in single precision: the ESP32's FPU has no double, so one is computed in software."""
import os
import re
import subprocess

from test_host_programs import FIRMWARE_INCLUDES, INCLUDES, REPO

CONTROL_PATH = [
    os.path.join(REPO, "esp32", "src", "motion.cpp"),
    os.path.join(REPO, "esp32", "include", "peripherals", "servo_controller.h"),
    os.path.join(REPO, "esp32", "include", "spot_pico", "residual_gait.h"),
]

# Unqualified, these are C's double functions with the ESP32's headers and float overloads with some hosts', so the
# compiler here need not see the promotion.
C_DOUBLE_CALL = re.compile(r"(?<![\w:.>])(?:sqrt|fmax|fmin|fabs|fmod|floor|ceil|round|pow|exp|hypot|a?sin|a?cos|a?tan|atan2)\(")


def _compile(source, *arguments):
    # The firmware's headers come in as system headers (-idirafter), whose warnings are off by default.
    return subprocess.run(
        [os.environ.get("CXX", "g++"), "-std=gnu++20", "-Ofast", "-DPB_ENABLE_MALLOC", "-DCONFIG_IDF_TARGET_ESP32S3=1",
         *[f"-I{p}" for p in INCLUDES], *[f"-idirafter{p}" for p in FIRMWARE_INCLUDES], *arguments, "-x", "c++", source],
        capture_output=True, text=True, check=True)


def _firmware_headers(source):
    listed = _compile(source, "-MM", "-MG", "-H").stderr
    headers = {os.path.normpath(line.lstrip(". ")) for line in listed.splitlines() if line.startswith(".")}
    return sorted(h for h in headers if h.startswith(FIRMWARE_INCLUDES[0]))


def test_no_float_is_promoted_to_double():
    promotions = set()
    for source in CONTROL_PATH:
        for line in _compile(source, "-fsyntax-only", "-Wdouble-promotion", "-Wsystem-headers").stderr.splitlines():
            if "-Wdouble-promotion" in line and os.path.normpath(line).startswith(os.path.join(REPO, "esp32")):
                promotions.add(line)
    assert not promotions, "\n".join(sorted(promotions))


def test_no_c_double_function_is_called():
    calls = []
    for path in sorted({*CONTROL_PATH, *(h for source in CONTROL_PATH for h in _firmware_headers(source))}):
        with open(path, encoding="utf-8") as f:
            for number, line in enumerate(f, 1):
                if C_DOUBLE_CALL.search(line.split("//")[0]) and not line.lstrip().startswith("*"):
                    calls.append(f"{path}:{number}: {line.strip()}")
    assert not calls, "\n".join(calls)
