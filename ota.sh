#!/bin/bash

# 40s Radio - Over-the-air update
# Usage: ./ota.sh [--no-build]
#
# Finds the radio on the home WiFi (40sradio.local) or, failing that, through
# its own hotspot (connect to "40sRadio", password radio1940, first).

set -e
cd "$(dirname "$0")"

HOTSPOT_IP="192.168.4.1"
if [ -z "$RADIO" ]; then
    if curl -s --max-time 3 "http://40sradio.local/info" >/dev/null 2>&1; then
        RADIO="40sradio.local"
    else
        RADIO="$HOTSPOT_IP"
    fi
fi
BIN="${BIN:-build/40s_radio.bin}"

echo "╔════════════════════════════════════════════╗"
echo "║       40s Radio - Over-the-Air Update      ║"
echo "╚════════════════════════════════════════════╝"
echo ""

field() {   # field <json> <key>
    python3 -c 'import json,sys; print(json.loads(sys.argv[1]).get(sys.argv[2], ""))' "$1" "$2"
}

radio_info() {
    curl -s --max-time 3 "http://$RADIO/info"
}

# The hotspot disappears while the radio reboots and the computer may hop
# back to another network; rejoin the WiFi connection we started on
WIFI_CONN=""
if [ "$RADIO" = "$HOTSPOT_IP" ] && command -v nmcli >/dev/null; then
    WIFI_CONN=$(nmcli -t -f NAME,TYPE connection show --active | grep ':802-11-wireless$' | head -1 | cut -d: -f1)
fi
rejoin_radio_wifi() {
    [ -n "$WIFI_CONN" ] && nmcli -w 10 connection up "$WIFI_CONN" >/dev/null 2>&1 || true
}

if [ "$1" != "--no-build" ]; then
    echo "→ Building firmware..."
    # ESP-IDF 5.3 doesn't support the system Python 3.14; use the 3.12 env if present
    if [ -d "$HOME/.espressif/python_env/idf5.3_py3.12_uv_env" ]; then
        export IDF_PYTHON_ENV_PATH="$HOME/.espressif/python_env/idf5.3_py3.12_uv_env"
    fi
    source ~/esp/v5.3/esp-idf/export.sh >/dev/null 2>&1
    idf.py build | grep -E "error|binary size" || true
fi

if [ ! -f "$BIN" ]; then
    echo "✗ $BIN not found - build first"
    exit 1
fi

echo "→ Looking for the radio at $RADIO..."
if ! BEFORE=$(radio_info) || [ -z "$BEFORE" ]; then
    echo "✗ Can't reach the radio."
    echo "  Put this computer on the same WiFi as the radio, or connect it to the"
    echo "  radio's own '40sRadio' WiFi (password: radio1940), and retry."
    exit 1
fi
OLD_VERSION=$(field "$BEFORE" version)
echo "  Running: $OLD_VERSION"

SIZE=$(stat -c %s "$BIN")
echo "→ Uploading $BIN ($((SIZE / 1024)) KB)..."
CURL_EXIT=0
RESULT=$(curl -s --show-error --fail-with-body --max-time 300 \
        -H "Content-Type: application/octet-stream" -H "X-Radio: 1" \
        --data-binary @"$BIN" "http://$RADIO/ota") || CURL_EXIT=$?
if [ "$CURL_EXIT" -eq 22 ]; then
    echo "✗ The radio refused it: $RESULT"
    echo "  It's still running $OLD_VERSION."
    exit 1
elif [ "$CURL_EXIT" -ne 0 ]; then
    # The radio restarts right after replying, so the reply can get lost;
    # the version it comes back with settles it
    echo "  The connection dropped. Checking whether the update went in..."
else
    echo "  $RESULT"
fi

echo "→ Waiting for the radio to restart (your WiFi may reconnect)..."
sleep 5
NEW=""
for i in $(seq 1 60); do
    NEW=$(radio_info) && [ -n "$NEW" ] && break
    [ $((i % 5)) -eq 0 ] && rejoin_radio_wifi
    sleep 1
done
if [ -z "$NEW" ]; then
    echo "✗ The radio didn't come back. Check http://$RADIO"
    exit 1
fi

NEW_VERSION=$(field "$NEW" version)
if [ "$NEW_VERSION" = "$OLD_VERSION" ]; then
    echo "✗ Still running $OLD_VERSION - the new firmware was rejected or rolled back."
    exit 1
fi
echo "  Now running: $NEW_VERSION"

echo "→ Waiting for the new firmware to prove itself (about 30 s)..."
for _ in $(seq 1 60); do
    INFO=$(radio_info) || { INFO=""; rejoin_radio_wifi; }
    if [ -n "$INFO" ] && [ "$(field "$INFO" state)" = "valid" ]; then
        echo ""
        echo "✓ Update complete and confirmed: $NEW_VERSION"
        exit 0
    fi
    sleep 2
done

echo "✗ The new firmware wasn't confirmed. If it restarted, the radio has rolled"
echo "  back to $OLD_VERSION - check http://$RADIO"
exit 1
