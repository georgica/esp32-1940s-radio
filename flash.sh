#!/bin/bash

# 40s Radio - Quick Flash Script
# Usage: ./flash.sh [port]

set -e

PORT="${1:-/dev/ttyACM0}"

echo "╔════════════════════════════════════════════╗"
echo "║      40s Radio - ESP-IDF Flash Script      ║"
echo "╚════════════════════════════════════════════╝"
echo ""

# Source ESP-IDF environment
echo "→ Sourcing ESP-IDF environment..."
# ESP-IDF 5.3 doesn't support the system Python 3.14; use the 3.12 env if present
if [ -d "$HOME/.espressif/python_env/idf5.3_py3.12_uv_env" ]; then
    export IDF_PYTHON_ENV_PATH="$HOME/.espressif/python_env/idf5.3_py3.12_uv_env"
fi
source ~/esp/v5.3/esp-idf/export.sh >/dev/null 2>&1

# Check if build exists
if [ ! -f "build/40s_radio.bin" ]; then
    echo "→ Build not found. Building firmware..."
    idf.py build
fi

# Flash
echo "→ Flashing to $PORT..."
idf.py -p "$PORT" flash

echo ""
echo "✓ Flash complete!"
echo ""
echo "To monitor serial output:"
echo "  idf.py -p $PORT monitor"
echo ""
echo "Or flash + monitor in one go:"
echo "  idf.py -p $PORT flash monitor"
echo ""

