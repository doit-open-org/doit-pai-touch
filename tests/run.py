#!/usr/bin/env python3
"""Build and run host tests without ESP-IDF, a radio or a display."""

import os
from pathlib import Path
import subprocess
import tempfile

TESTS = Path(__file__).resolve().parent
MAIN = TESTS.parent / "main"
DISPLAY = MAIN / "board" / "display"
WIFI = MAIN / "wifi"


def run_test(output, sources, *flags):
    subprocess.run([
        os.environ.get("CXX", "clang++"), "-std=c++20", "-Wall", "-Wextra", "-Werror",
        "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
        "-I", MAIN, *flags, *sources, "-o", output,
    ], check=True)
    subprocess.run([output], check=True)


def main():
    with tempfile.TemporaryDirectory(prefix="pai-touch-tests-") as tmp:
        root = Path(tmp)
        run_test(root / "chat", [TESTS / "chat" / "session_test.cc"], "-pthread")
        run_test(root / "soft-start", [TESTS / "audio" / "soft_start_test.cc"])

        display = TESTS / "display"
        run_test(root / "rotation", [display / "rotation_test.cc"], "-I", DISPLAY)
        for lines in (4, 8):
            run_test(root / f"dma-{lines}",
                     [display / "spi_dma_test.cc", DISPLAY / "spi_dma.cc"],
                     f"-DPAI_LCD_TRANSFER_LINES={lines}", "-I", display / "spi_stubs",
                     "-I", DISPLAY)

        # Substitute only the IDF headers consumed by the real Wi-Fi implementation.
        for name in ("esp_wifi", "esp_wifi_default", "esp_event", "esp_log", "esp_netif",
                     "esp_timer", "nvs"):
            (root / f"{name}.h").write_text('#include "fake_idf.h"\n')
        wifi = TESTS / "wifi"
        run_test(root / "wifi", [wifi / "radio_test.cc", WIFI / "manager.cc", WIFI / "profiles.cc"],
                 "-I", root, "-I", wifi, "-I", WIFI, "-pthread")


if __name__ == "__main__":
    main()
