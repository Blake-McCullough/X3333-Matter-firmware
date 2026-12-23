#!/usr/bin/env python3
"""Reject a non-ESP32 app image or one too large for the assumed WLED OTA slot."""
from pathlib import Path
import hashlib
import sys

limit = 0x180000
source = Path(sys.argv[1])
data = source.read_bytes()
if not 0 < len(data) <= limit:
    raise SystemExit(f"Application size {len(data)} exceeds assumed limit {limit} or is empty")
# ESP32 image magic, ESP32 chip ID (little-endian) and esp_app_desc magic.
# App description starts after 24-byte image header and 8-byte first segment header.
if len(data) < 36 or data[0] != 0xE9 or data[12:14] != b"\x00\x00":
    raise SystemExit("Not a classic ESP32 image")
if data[32:36] != bytes.fromhex("3254cdab"):
    raise SystemExit("Not a standalone ESP-IDF application image")
out = Path("dist")
out.mkdir(exist_ok=True)
(out / "x3333-matter.bin").write_bytes(data)
digest = hashlib.sha256(data).hexdigest()
(out / "SHA256SUMS.txt").write_text(f"{digest}  x3333-matter.bin\n")
(out / "READ-BEFORE-FLASHING.txt").write_text(
    "EXPERIMENTAL: compile and image checks are not hardware compatibility tests.\n"
    f"Image size: {len(data)} bytes; assumed slot: {limit} bytes.\n"
    "Confirm actual WLED partition layout and have a tested UART recovery method before flashing. Matter OTA will overwrite the other app slot.\n"
    "Uses Matter example attestation credentials; v0.1 paired in Apple Home and v0.2.1 installed over Matter OTA in user testing.\n"
    "No automatic rollback guarantee. For WLED use only x3333-matter.bin; for Matter OTA use x3333-matter.ota.\n"
)
print(f"Application passed basic format and assumed size checks: {len(data)}/{limit} bytes, {limit - len(data)} free ({100 * (limit - len(data)) / limit:.1f}%)")
