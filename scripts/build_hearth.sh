#!/usr/bin/env bash
# Builds Hearth Home with the same pinned toolchain as AURA Desk
# (Arduino-ESP32 3.1.1 + esp32-3.1.1-h high-performance SDK). See docs/FIRMWARE_BUILD.md.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CLI="${ARDUINO_CLI:-$ROOT/.toolchains/bin/arduino-cli}"
CONFIG="${ARDUINO_CONFIG:-$ROOT/.toolchains/arduino-cli.yaml}"
SKETCH="$ROOT/firmware/HearthHome"; BUILD="$ROOT/build/HearthHome"
VERSION="$(sed -n 's/^#define HEARTH_VERSION "\([0-9.]*\)"$/\1/p' "$SKETCH/firmware_version.h")"
[[ "$VERSION" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo 'Invalid firmware version header.' >&2; exit 1; }
OUTPUT="$ROOT/releases/hearth-home-$VERSION"
[[ -x "$CLI" && -f "$CONFIG" ]] || { echo 'Pinned local Arduino toolchain missing. See docs/FIRMWARE_BUILD.md.' >&2; exit 1; }
SDKCONFIG="$("$CLI" --config-file "$CONFIG" config get directories.data)/packages/esp32/tools/esp32-arduino-libs/idf-release_v5.3-cfea4f7c-v1/esp32s3/dio_opi/include/sdkconfig.h"
grep -q '^#define CONFIG_SPIRAM_XIP_FROM_PSRAM 1$' "$SDKCONFIG" || { echo 'Matching high-performance SDK with XIP from PSRAM is required.' >&2; exit 1; }
# Household logic tests run on the host before every firmware build.
JSON="$("$CLI" --config-file "$CONFIG" config get directories.user)/libraries/ArduinoJson/src"
c++ -std=c++17 -O1 -Wall -I"$JSON" "$ROOT/tests/hearth/test_hub.cpp" "$SKETCH/hub.cpp" -o "$ROOT/build/hearth_test_hub" && "$ROOT/build/hearth_test_hub"
FQBN='esp32:esp32:esp32s3:PSRAM=opi,FlashMode=dio,FlashSize=16M,CPUFreq=240,LoopCore=1,EventsCore=1,USBMode=hwcdc,CDCOnBoot=default,MSCOnBoot=default,DFUOnBoot=default,UploadMode=default,PartitionScheme=custom,UploadSpeed=115200,DebugLevel=none,EraseFlash=none'
mkdir -p "$BUILD" "$OUTPUT"
"$CLI" --config-file "$CONFIG" compile --jobs 4 --fqbn "$FQBN" \
  --build-property 'compiler.optimization_flags=-O2' \
  --build-property "compiler.c.extra_flags=-DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE -ffile-prefix-map=$ROOT=. -fdebug-prefix-map=$ROOT=." \
  --build-property "compiler.cpp.extra_flags=-DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE -DNETWORK_EVENTS_MUTEX -ffile-prefix-map=$ROOT=. -fdebug-prefix-map=$ROOT=." \
  --build-path "$BUILD" --output-dir "$OUTPUT" "$SKETCH"
# Arduino's merged image assumes the default layout; it is wrong for this OTA table.
rm -f "$OUTPUT/HearthHome.ino.merged.bin"
(cd "$OUTPUT" && shasum -a 256 HearthHome.ino.bin > SHA256SUMS 2>/dev/null || sha256sum HearthHome.ino.bin > SHA256SUMS)
echo "Hearth Home $VERSION: $OUTPUT/HearthHome.ino.bin"
