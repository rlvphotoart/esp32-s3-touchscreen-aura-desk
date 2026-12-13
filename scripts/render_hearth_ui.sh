#!/usr/bin/env bash
# Renders every Hearth Home screen on the host from the real LVGL sources with
# fixture data (no device needed). Output: PNGs in $1 (default build/hearth-preview).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LVGL="${LVGL_DIR:-$ROOT/.toolchains/arduino/user/libraries/lvgl}"
JSON="${ARDUINOJSON_DIR:-$ROOT/.toolchains/arduino/user/libraries/ArduinoJson}/src"
SKETCH="$ROOT/firmware/HearthHome"; OUT="${1:-$ROOT/build/hearth-preview}"; WORK="$ROOT/build/hearth-preview-host"
mkdir -p "$OUT" "$WORK/obj"
FLAGS=(-DLV_CONF_INCLUDE_SIMPLE -DLV_LVGL_H_INCLUDE_SIMPLE -I"$SKETCH" -I"$LVGL" -I"$LVGL/src")
if [ ! -f "$WORK/liblvgl.a" ]; then
  find "$LVGL/src" -name '*.c' | while read -r f; do echo "$f"; done | \
    xargs -P 4 -I{} sh -c 'cc -O1 -w '"${FLAGS[*]}"' -c "{}" -o "'"$WORK"'/obj/$(echo "{}" | cksum | cut -d" " -f1).o"'
  ar rcs "$WORK/liblvgl.a" "$WORK"/obj/*.o
fi
c++ -std=c++17 -O1 -w "${FLAGS[@]}" -I"$JSON" "$ROOT/firmware/hearth_ui_preview/render.cpp" "$SKETCH/ui.cpp" "$SKETCH/hub.cpp" "$WORK/liblvgl.a" -o "$WORK/render"
HEARTH_PREVIEW_OUT="$OUT" "$WORK/render"
python3 - "$OUT" <<'PY'
import sys,glob,os
from PIL import Image
for f in glob.glob(os.path.join(sys.argv[1],'*.ppm')):
    Image.open(f).save(f[:-4]+'.png'); os.remove(f)
PY
echo "Previews: $OUT"
