#!/bin/bash

/usr/bin/slcand -o -c -S 115200 /dev/ttyAMA2 slcan0

# slcand creates slcan0 asynchronously after attaching the line discipline, so
# poll for it rather than sleeping a fixed amount and hoping.
for i in $(seq 50); do
    [ -d /sys/class/net/slcan0 ] && exec /usr/sbin/ip link set slcan0 up
    sleep 0.1
done
echo "slcan0 never appeared" >&2
exit 1
