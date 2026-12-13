#!/usr/bin/env bash
# USB install of a Hearth Home application image on the Jingcai ESP32-4848S040C board.
# Writes the image into BOTH OTA slots so whichever slot the bootloader selects starts
# Hearth. NVS (Wi-Fi, settings) and the storage partition (household data) are untouched.
# Usage: scripts/flash_hearth_usb_mac.sh path/to/HearthHome.ino.bin [serial-port]
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BIN="${1:?Pass the HearthHome.ino.bin from the release}"
PY="${ESP_PY:-$ROOT/.venv/bin/python}"
PORT="${2:-$(ls /dev/cu.usbserial-* 2>/dev/null | head -1)}"
[ -n "$PORT" ] || { echo "ESP32 serial port not found. Plug in the USB cable."; exit 1; }
echo "SHA-256 $(shasum -a 256 "$BIN" | cut -c1-64) — compare with the release SHA256SUMS"
"$PY" -m esptool --chip esp32s3 --port "$PORT" --baud 115200 write-flash 0x20000 "$BIN" 0x520000 "$BIN"
echo "Done. The display restarts into Hearth Home."
