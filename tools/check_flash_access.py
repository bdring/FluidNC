#!/usr/bin/env python3
"""Reject new direct internal-flash writes outside the FileStream guard.

FileStream acquires a FlashSession automatically for flash-volume file writes.
New code should use FileStream, or wrap a direct flash call in a FlashSession.

Existing direct writers in NVS, the firmware-update path, ArduinoOTA, and
ESP-NOW are outside this change's scope.  They are listed as explicit
exceptions rather than silently excluded.  Keep this list small and remove
entries as those paths gain their own guards.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SCAN_DIRS = [ROOT / "FluidNC" / "src", ROOT / "FluidNC" / "esp32"]

# Existing direct flash/NVS writers that are deliberately out of scope for the
# FileStream FlashSession guard.  New files should not be added here without a
# deliberate decision to leave that writer unguarded.
EXCEPTIONS = {
    "FluidNC/esp32/nvs.cpp": "NVS settings writes are outside the FileStream guard",
    "FluidNC/src/WebUI/WebUIServer.cpp": "firmware-update path is outside the FileStream guard",
    "FluidNC/esp32/OTA.cpp": "ArduinoOTA is outside the FileStream guard",
    "FluidNC/esp32/ESPNow/ESPNowConfig.cpp": "ESP-NOW NVS is outside the FileStream guard",
}

FORBIDDEN = [
    re.compile(r"\besp_flash_write\b"),
    re.compile(r"\besp_flash_erase"),
    re.compile(r"\besp_partition_write\b"),
    re.compile(r"\besp_partition_erase"),
    re.compile(r"\bnvs_set_"),
    re.compile(r"\bnvs_commit\b"),
    re.compile(r"\bnvs_erase_"),
    re.compile(r"\bUpdate\.(begin|write|end)\b"),
]

violations = []
for directory in SCAN_DIRS:
    for path in directory.rglob("*"):
        if path.suffix not in (".c", ".cpp", ".h", ".hpp"):
            continue
        rel = path.relative_to(ROOT).as_posix()
        if rel in EXCEPTIONS:
            continue
        try:
            lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        except OSError as exc:
            print(f"{rel}: cannot read: {exc}", file=sys.stderr)
            continue
        for number, line in enumerate(lines, 1):
            for pattern in FORBIDDEN:
                if pattern.search(line):
                    violations.append((rel, number, line.strip()))
                    break

if violations:
    print("Direct flash-write APIs must be wrapped in a FlashSession:")
    for rel, number, line in violations:
        print(f"  {rel}:{number}: {line}")
    print("\nUse FileStream for flash file writes, or add a FlashSession around the call.")
    print("Files listed in EXCEPTIONS are existing writers outside the current scope.")
    sys.exit(1)

print("flash access check: ok")
