#!/usr/bin/env python3
"""Turn the release build into the web installer's files (sfttech2000/retro-s3-flasher).

    pio run -e es3c28p_release
    python tools/make_flasher_bins.py <installer>/firmware

    boot.bin    @0x0       bootloader (0x0) + partition table (0x8000)
    app.bin     @0xe000    boot_app0 / otadata (0xe000) + firmware (0x10000)
    cheats.bin  @0x610000  the built-in cheat pack (tools/cheats.bin, see make_cheatpack.py)

boot and app are split to step over NVS (0x9000-0xDFFF, the settings): updating keeps them.
Saves live on the microSD card and are never touched.
"""
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, ".pio", "build", "es3c28p_release")
PIO = os.path.join(os.path.expanduser("~"), ".platformio")
ESPTOOL = os.path.join(PIO, "packages", "tool-esptoolpy", "esptool.py")
BOOT_APP0 = os.path.join(PIO, "packages", "framework-arduinoespressif32", "tools", "partitions", "boot_app0.bin")

out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "flasher-bins")
os.makedirs(out, exist_ok=True)


def merge(name, parts, target_offset="0x0"):
    path = os.path.join(out, name)
    subprocess.run([sys.executable, ESPTOOL, "--chip", "esp32s3", "merge_bin", "-o", path,
                    "--flash_mode", "keep", "--flash_freq", "keep", "--flash_size", "keep",
                    "--target-offset", target_offset] + parts, check=True, stdout=subprocess.DEVNULL)
    print("%-10s %8d B" % (name, os.path.getsize(path)))


merge("boot.bin", ["0x0", os.path.join(BUILD, "bootloader.bin"), "0x8000", os.path.join(BUILD, "partitions.bin")])
merge("app.bin", ["0xe000", BOOT_APP0, "0x10000", os.path.join(BUILD, "firmware.bin")], "0xe000")
shutil.copy(os.path.join(ROOT, "tools", "cheats.bin"), os.path.join(out, "cheats.bin"))
print("%-10s %8d B" % ("cheats.bin", os.path.getsize(os.path.join(out, "cheats.bin"))))
