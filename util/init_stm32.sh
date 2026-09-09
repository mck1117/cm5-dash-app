#!/bin/bash

set -euo pipefail

if [[ $(/usr/bin/id -u) -ne 0 ]]; then
    echo "must be run as root"
    exit
fi

hex_file=""
if [[ $# -gt 0 ]]; then
    hex_file="$1"
    if [[ ! -f "$hex_file" ]]; then
        echo "no such file: $hex_file"
        exit 1
    fi
fi

# BOOT0 -> high
pinctrl set 27 op dh

# Reset the chip with a short delay so it sticks
pinctrl set 17 op dh
sleep 0.5
pinctrl set 17 ip

sleep 0.5

# Release BOOT0 so it'll reboot normally later
pinctrl set 27 ip

if [[ -n "$hex_file" ]]; then
    # Flash the given hex file
    stm32flash -w "$hex_file" -v -g 0x0 /dev/ttyAMA2
else
    # Poke the STM32
    stm32flash /dev/ttyAMA2
fi
