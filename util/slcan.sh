#!/bin/bash

/usr/bin/slcand -o -c -S 115200 /dev/ttyAMA2 slcan0
sleep 1
/usr/sbin/ip link set slcan0 up
