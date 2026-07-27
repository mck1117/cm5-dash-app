#!/bin/bash
# Configure u-blox MAX-M10S for track car lap timing / datalogging
#
# Idempotent: if the device is already fully configured in BBR, restores
# 10 Hz to RAM and exits 0 without touching persistent storage.
# Handles both cold start (no BBR: factory defaults 9600/1Hz/Portable) and
# warm start (BBR live: already at 115200/10Hz/Automotive).
#
# Requirements:
#   - gpsd and gpsd.socket must be stopped before running
#   - pyserial installed (pip3 install pyserial)
#   - user must have r/w access to the serial device
#
# Usage:
#   sudo systemctl stop gpsd gpsd.socket
#   ./configure_gps.sh [DEVICE]
#   sudo systemctl start gpsd gpsd.socket
#
# Settings applied to RAM + BBR (layer 3):
#   CFG-UART1-BAUDRATE   115200  (factory 9600 saturates at 10 Hz)
#   CFG-NAVSPG-DYNMODEL  4       (Automotive: ≤220 mph / ≤2g)
#   CFG-RATE-MEAS        100 ms  (10 Hz; M10S max with GPS+GLO+GAL+BDS)
#   CFG-RATE-NAV         1       (1 solution per measurement epoch)

set -euo pipefail

DEVICE="${1:-/dev/ttyAMA4}"
PROT="34.10"
LAYER=3   # RAM (bit 0) | BBR (bit 1)
BAUD=""   # set by detect_baud_and_slow_down

die() { echo "ERROR: $*" >&2; exit 1; }

[[ -e "$DEVICE" ]] || die "device $DEVICE not found"

# ---------------------------------------------------------------------------
# Helpers
# ---------------------------------------------------------------------------

# Flush the kernel serial input buffer using pyserial.
# Prevents stale 10 Hz nav messages from burying ACK responses.
flush_serial() {
    python3 -c "
import serial
with serial.Serial('$DEVICE', $1, timeout=0) as s:
    s.reset_input_buffer()
" 2>/dev/null || true
}

ubx() { ubxtool -f "$DEVICE" -s "$BAUD" -P "$PROT" "$@"; }

# Send a VALSET, flush first, check for ACK in the response.
ack_or_die() {
    local label="$1"; shift
    local out
    flush_serial "$BAUD"
    out=$(ubx "$@" 2>&1) || true
    if [[ "$out" == *"UBX-ACK-ACK"* ]]; then
        echo "  OK  $label"
    else
        echo "  FAIL $label"
        echo "$out" | grep -E "ACK|NAK|ERROR" >&2
        die "VALSET rejected for: $label"
    fi
}

# Read a key's value from the BBR layer specifically.
get_bbr() {
    local key="$1" out
    flush_serial "$BAUD"
    out=$(ubx -g "$key" 2>&1) || true
    echo "$out" | awk "/layers \\(bbr\\)/{f=1} f && /item $key/{print \$NF; exit}"
}

# ---------------------------------------------------------------------------
# Baud rate detection — also slows device to 1 Hz (RAM only) so subsequent
# config reads/writes aren't drowned by nav message floods.
# ---------------------------------------------------------------------------
detect_baud_and_slow_down() {
    local baud out
    for baud in 115200 9600; do
        flush_serial "$baud"
        out=$(ubxtool -f "$DEVICE" -s "$baud" -P "$PROT" -z CFG-RATE-MEAS,1000,1 2>&1) || true
        if [[ "$out" == *"UBX-ACK-ACK"* ]]; then
            BAUD="$baud"
            return 0
        fi
    done
    return 1
}

# ---------------------------------------------------------------------------
# Baud rate change: 9600 → 115200.
# The M10S sends the VALSET ACK at the NEW baud rate, so we can't look for it
# at 9600. Instead: send the VALSET, then verify by reconnecting at 115200.
# ---------------------------------------------------------------------------
change_baud_to_115200() {
    flush_serial 9600
    ubxtool -f "$DEVICE" -s 9600 -P "$PROT" \
        -z CFG-UART1-BAUDRATE,115200,$LAYER > /dev/null 2>&1 || true
    sleep 0.2
    flush_serial 115200
    local out
    out=$(ubxtool -f "$DEVICE" -s 115200 -P "$PROT" -p MON-VER 2>&1) || true
    if [[ "$out" == *"swVersion"* ]]; then
        BAUD=115200
        echo "  OK  CFG-UART1-BAUDRATE = 115200"
    else
        die "baud change failed — device not responding at 115200"
    fi
}

# ---------------------------------------------------------------------------
echo "Detecting baud rate on $DEVICE ..."
detect_baud_and_slow_down \
    || die "no ACK at 115200 or 9600 — is gpsd stopped?"
echo "Connected at ${BAUD} bps (device now at 1 Hz)"

# ---------------------------------------------------------------------------
# At 1 Hz and quiet. If already at 115200, check whether BBR is fully correct.
# ---------------------------------------------------------------------------
if [[ "$BAUD" == "115200" ]]; then
    echo "Checking BBR configuration ..."
    dyn=$(get_bbr CFG-NAVSPG-DYNMODEL)
    rate=$(get_bbr CFG-RATE-MEAS)
    nav=$(get_bbr CFG-RATE-NAV)
    echo "  BBR: dynmodel=${dyn:-unset}  rate-meas=${rate:-unset}  rate-nav=${nav:-unset}"

    if [[ "${dyn:-}" == "4" && "${rate:-}" == "100" && "${nav:-}" == "1" ]]; then
        # BBR is correct — restore 10 Hz in RAM (RAM was slowed to 1 Hz above)
        flush_serial "$BAUD"
        ubx -z CFG-RATE-MEAS,100,1 > /dev/null 2>&1 || true
        echo "Already configured. Restored 10 Hz in RAM."
        exit 0
    fi
    echo "BBR incomplete — applying full configuration ..."
fi

# ---------------------------------------------------------------------------
echo ""
echo "Applying configuration (layer $LAYER = RAM + BBR) ..."

if [[ "$BAUD" == "9600" ]]; then
    change_baud_to_115200
else
    ack_or_die "CFG-UART1-BAUDRATE = 115200" -z CFG-UART1-BAUDRATE,115200,$LAYER
fi

ack_or_die "CFG-NAVSPG-DYNMODEL = 4 (Automotive)"  -z CFG-NAVSPG-DYNMODEL,4,$LAYER
ack_or_die "CFG-RATE-NAV = 1 (1:1 nav:meas)"       -z CFG-RATE-NAV,1,$LAYER
# Rate last — device jumps to 10 Hz immediately on ACK
ack_or_die "CFG-RATE-MEAS = 100 ms (10 Hz)"        -z CFG-RATE-MEAS,100,$LAYER

# ---------------------------------------------------------------------------
sleep 0.5
echo ""
echo "Verifying ..."

verify() {
    local key="$1" expect_ram="$2" expect_bbr="$3" out vals
    flush_serial "$BAUD"
    out=$(ubx -g "$key" 2>&1) || true
    mapfile -t vals < <(echo "$out" | awk "/item $key/{print \$NF}")
    local ram="${vals[0]:-?}" bbr="${vals[1]:-?}" status="OK"
    [[ "$ram" == "$expect_ram" && "$bbr" == "$expect_bbr" ]] || status="MISMATCH"
    printf "  %-35s RAM=%-8s BBR=%-8s [%s]\n" "$key" "$ram" "$bbr" "$status"
    [[ "$status" == "OK" ]]
}

ok=true
verify CFG-UART1-BAUDRATE  115200 115200 || ok=false
verify CFG-NAVSPG-DYNMODEL 4      4      || ok=false
verify CFG-RATE-MEAS        100    100    || ok=false
verify CFG-RATE-NAV         1      1      || ok=false

echo ""
$ok && echo "Configuration complete. Restart gpsd to resume normal operation." \
    || { echo "One or more values did not verify." >&2; exit 1; }
