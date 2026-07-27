#!/bin/bash
# Dump CAN bus traffic to a timestamped log file.
# Usage: ./candump-log.sh [interface]
# Default interface: can0

IFACE="${1:-can0}"
LOGDIR="${CANDUMP_LOGDIR:-/home/pi/candump-logs}"
#FILENAME="candump_$(date +%Y%m%d_%H%M%S).log"

mkdir -p "$LOGDIR"
cd "$LOGDIR"

candump -l "$IFACE"
