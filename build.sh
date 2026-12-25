#!/usr/bin/env bash
# Compile and upload the example sketches with arduino-cli (https://arduino.github.io/arduino-cli/).
#
#   ./build.sh setup                          once: install the ESP32 core and the libraries
#   ./build.sh                                compile every example
#   ./build.sh examples/01_Hello              compile one sketch
#   ./build.sh examples/01_Hello /dev/ttyACM0 compile and upload it (find the port with `arduino-cli board list`)
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")"

CORE_VERSION="3.3.12"
CORE_URL="https://espressif.github.io/arduino-esp32/package_esp32_index.json"
GFX_VERSION="2.0.1"
BUSIO_VERSION="1.17.4"
# 16 MB flash, 3 MB per app, 8 MB PSRAM, and Serial over the USB port.
FQBN="esp32:esp32:esp32s3:FlashSize=16M,PartitionScheme=app3M_fat9M_16MB,PSRAM=opi,CDCOnBoot=cdc"

command -v arduino-cli >/dev/null || { echo "arduino-cli not found: https://arduino.github.io/arduino-cli/" >&2; exit 1; }

compile() {
  echo "== $1"
  arduino-cli compile --fqbn "$FQBN" --libraries libraries --warnings default \
    --build-path "$PWD/build/$(basename "$1")" "$1"
}

if [[ "${1:-}" == setup ]]; then
  arduino-cli core update-index --additional-urls "$CORE_URL"
  arduino-cli core install "esp32:esp32@$CORE_VERSION" --additional-urls "$CORE_URL"
  arduino-cli lib install "Adafruit GFX Library@$GFX_VERSION" "Adafruit BusIO@$BUSIO_VERSION"
elif [[ -z "${1:-}" ]]; then
  for sketch in examples/*/; do
    compile "${sketch%/}"
  done
else
  sketch="${1%/}"
  compile "$sketch"
  if [[ -n "${2:-}" ]]; then
    arduino-cli upload --fqbn "$FQBN" --port "$2" --input-dir "build/$(basename "$sketch")" "$sketch"
  fi
fi
