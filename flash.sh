#!/bin/bash
set -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -L)"
cd "$SCRIPT_DIR"

# Resolve Python interpreter with esptool + pyserial
PYTHON_BIN=""
if [ -n "$IDF_PYTHON_ENV_PATH" ] && [ -x "$IDF_PYTHON_ENV_PATH/bin/python" ]; then
    PYTHON_BIN="$IDF_PYTHON_ENV_PATH/bin/python"
elif [ -x "$HOME/.platformio/penv/bin/python" ]; then
    PYTHON_BIN="$HOME/.platformio/penv/bin/python"
elif command -v python3 >/dev/null 2>&1; then
    PYTHON_BIN="python3"
else
    PYTHON_BIN="python"
fi

detect_port() {
    if [[ "$(uname -s)" == "Darwin" ]]; then
        ls /dev/cu.usbmodem* 2>/dev/null | head -n 1
    else
        ls /dev/ttyACM* /dev/ttyUSB* 2>/dev/null | head -n 1
    fi
}

PORT="${1:-$(detect_port)}"

if [ -z "$PORT" ]; then
    echo "Error: No ESP32-S3 USB CDC serial port detected."
    echo "Usage: ./flash.sh [/dev/cu.usbmodemXXXX | /dev/ttyACM0]"
    exit 1
fi

echo "Putting ESP32-S3 into bootloader mode via 1200-baud touch on $PORT..."
"$PYTHON_BIN" -c "
import serial, time
try:
    s = serial.Serial('$PORT', 1200)
    s.close()
    time.sleep(1.2)
except Exception:
    pass
" 2>/dev/null || true

# Wait briefly for device to re-enumerate
sleep 1

NEW_PORT="$(detect_port)"
if [ -n "$NEW_PORT" ]; then
    PORT="$NEW_PORT"
fi

echo "Flashing SG Edition (A LAB) firmware to device on port $PORT..."

ESPTOOL="$PYTHON_BIN -m esptool"

APP_BIN=""
if [ -f "build/jarvis.bin" ]; then
    APP_BIN="build/jarvis.bin"
elif [ -f "build/xiaozhi.bin" ]; then
    APP_BIN="build/xiaozhi.bin"
fi

if [ -f "build/merged-binary.bin" ]; then
    echo "Flashing build/merged-binary.bin to 0x0..."
    $ESPTOOL --chip esp32s3 -p "$PORT" -b 921600 --before default_reset --after hard_reset write_flash 0x0 build/merged-binary.bin
elif [ -n "$APP_BIN" ]; then
    echo "Flashing individual partitions ($APP_BIN)..."
    $ESPTOOL --chip esp32s3 -p "$PORT" -b 921600 --before default_reset --after hard_reset write_flash \
        --flash_mode dio --flash_size 16MB --flash_freq 80m \
        0x0 build/bootloader/bootloader.bin \
        0x8000 build/partition_table/partition-table.bin \
        0xd000 build/ota_data_initial.bin \
        0x20000 "$APP_BIN" \
        0x800000 build/generated_assets.bin
else
    echo "Error: No build binaries found. Run ./build.sh first!"
    exit 1
fi

echo ""
echo "============================================================"
echo " SG Edition (A LAB) firmware flashed successfully!"
echo " Monitor serial output with:"
echo "   $PYTHON_BIN -m serial.tools.miniterm $PORT 115200"
echo "============================================================"
