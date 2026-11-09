#!/usr/bin/env bash
# Compile and flash the weather node sketch to an ESP32-C3 SuperMini (4MB flash).
# It uses the core's default partition table (1.25MB app + OTA slot + NVS).
#
# Usage:
#   ./scripts/deploy.sh                 # compile + upload
#   ./scripts/deploy.sh --compile-only  # compile, don't upload
#   ./scripts/deploy.sh --erase         # erase the whole chip, then upload
#                                       # (also wipes the NH3 calibration and saved channel)
#   PORT=/dev/ttyUSB1 ./scripts/deploy.sh
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

COMPILE_ONLY=0
ERASE=0
for arg in "$@"; do
  case "$arg" in
    --compile-only) COMPILE_ONLY=1 ;;
    --erase) ERASE=1 ;;
    *) echo "Unknown option: $arg" >&2; exit 1 ;;
  esac
done

SKETCH=.

# Same step() helper as esp32-bdshare's deploy scripts: on success only the
# interesting lines are shown, on failure the whole output is printed and the
# script stops.
step() {
  local keep=$1 label=$2
  shift 2
  local out status=0
  out=$("$@" 2>&1) || status=$?
  out=$(printf '%s\n' "$out" | tr '\r' '\n')
  if [ "$status" -ne 0 ]; then
    printf '%s\n' "$out" >&2
    echo "failed: $label" >&2
    exit "$status"
  fi
  if [ -n "${SHOW:-}" ]; then
    printf '%s\n' "$out" | grep -E "$SHOW" || true
  else
    printf '%s\n' "$out" | tail -n "$keep"
  fi
}

# ESP32C3 Dev Module, 4MB flash. CDCOnBoot=cdc sends Serial to the SuperMini's
# native USB port, which is also the only port it has.
FQBN='esp32:esp32:esp32c3:CDCOnBoot=cdc,FlashSize=4M'
BUILD_DIR=build

export PATH="$HOME/.local/bin:$PATH"
need() { command -v "$1" >/dev/null 2>&1 || { echo "missing: $1 -- run make setup-env" >&2; exit 1; }; }
need arduino-cli

[ -f secrets.h ] || {
  echo "missing secrets.h -- copy secrets.h.example and set nodeKey" >&2
  exit 1
}

echo "=== compile esp32c3_supermini_weather_node ==="
step 2 "compile" \
  arduino-cli compile --fqbn "$FQBN" --build-path "$BUILD_DIR" "$SKETCH"

[ "$COMPILE_ONLY" -eq 1 ] && exit 0

PORT=${PORT:-$(ls /dev/cu.usbmodem* /dev/ttyACM* /dev/cu.usbserial* /dev/ttyUSB* 2>/dev/null | head -1 || true)}
[ -n "$PORT" ] || { echo "no /dev/ttyACM* (or /dev/cu.usbmodem*) found; plug the board in, or set PORT=..." >&2; exit 1; }

# EraseFlash=all wipes everything else too, including NVS (NH3 calibration).
# If the upload can't connect: hold BOOT, tap RESET (or replug), release BOOT.
UPLOAD_FQBN=$FQBN
if [ "$ERASE" -eq 1 ]; then
  UPLOAD_FQBN="$FQBN,EraseFlash=all"
  echo "=== erase whole flash + upload firmware -> $PORT ==="
else
  echo "=== upload firmware -> $PORT ==="
fi
step 1 "upload firmware (port busy? close any serial monitor; or hold BOOT while plugging in)" \
  arduino-cli upload -p "$PORT" --fqbn "$UPLOAD_FQBN" --input-dir "$BUILD_DIR" "$SKETCH"

echo
echo "flashed : weather node -> $PORT"
echo "watch boot output with: make monitor PORT=$PORT"
