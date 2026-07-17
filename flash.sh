#!/bin/bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BIN_PATH="$SCRIPT_DIR/build/esp32.esp32.esp32c3/clawd_mochi.ino.merged.bin"
BAUD="${FLASH_BAUD:-921600}"

find_esptool() {
  local arduino_dir="$HOME/Library/Arduino15/packages/esp32/tools/esptool_py"
  if [[ -d "$arduino_dir" ]]; then
    local bundled
    bundled="$(find "$arduino_dir" -maxdepth 2 -type f -name esptool | sort -V | tail -n 1)"
    if [[ -n "$bundled" ]]; then
      ESPTOOL_CMD=("$bundled")
      return 0
    fi
  fi

  if python3 -m esptool version >/dev/null 2>&1; then
    ESPTOOL_CMD=(python3 -m esptool)
    return 0
  fi

  return 1
}

find_port() {
  local matches=()
  local pattern
  for pattern in /dev/cu.usbmodem* /dev/cu.wchusbserial* /dev/cu.SLAB_USBtoUART* /dev/cu.usbserial*; do
    for device in $pattern; do
      [[ -e "$device" ]] && matches+=("$device")
    done
  done

  if [[ ${#matches[@]} -eq 1 ]]; then
    printf '%s\n' "${matches[0]}"
    return 0
  fi

  if [[ ${#matches[@]} -gt 1 ]]; then
    echo "Detected multiple serial ports. Pass the target port explicitly:" >&2
    printf '  %s\n' "${matches[@]}" >&2
    return 1
  fi

  echo "No ESP32 serial port detected. Pass the target port explicitly, for example:" >&2
  echo "  ./flash.sh /dev/cu.usbmodemXXXX" >&2
  return 1
}

usage() {
  cat <<EOF
Usage: ./flash.sh [serial-port]

Environment variables:
  FLASH_BAUD   Override baud rate (default: 921600)

Examples:
  ./flash.sh /dev/cu.usbmodem1101
  FLASH_BAUD=460800 ./flash.sh
EOF
}

if [[ "${1:-}" == "-h" || "${1:-}" == "--help" ]]; then
  usage
  exit 0
fi

if [[ ! -f "$BIN_PATH" ]]; then
  echo "Firmware image not found:"
  echo "  $BIN_PATH"
  exit 1
fi

if ! find_esptool; then
  echo "Unable to find esptool."
  echo "Install ESP32 board support in Arduino IDE, or run: python3 -m pip install esptool"
  exit 1
fi

PORT="${1:-}"
if [[ -z "$PORT" ]]; then
  PORT="$(find_port)" || exit 1
fi

echo "Flashing $BIN_PATH"
echo "Port: $PORT"
echo "Baud: $BAUD"
"${ESPTOOL_CMD[@]}" \
  --chip esp32c3 \
  --port "$PORT" \
  --baud "$BAUD" \
  --before default-reset \
  --after hard-reset \
  write_flash \
  --flash-mode dio \
  --flash-freq 80m \
  --flash-size 4MB \
  0x0 "$BIN_PATH"
