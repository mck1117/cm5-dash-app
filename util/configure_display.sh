#!/bin/bash
# Point /dev/dri/by-path/platform-gpu-card at the CM5's DSI display controller.
#
# raylib's DRM backend opens platform-gpu-card first. That's normally vc4, but
# with HDMI disabled vc4 has no display outputs (the panel is on the RP1 DSI
# controller), so raylib fails with "No suitable DRM connector found".
#
# Usage:
#   sudo ./util/configure_display.sh              install the udev rule
#   sudo ./util/configure_display.sh --uninstall  remove it

set -euo pipefail

RULE_FILE=/etc/udev/rules.d/99-raydash-display.rules
DSI_DEVICE=1f00130000.dsi
LINK=/dev/dri/by-path/platform-gpu-card
RULE='SUBSYSTEM=="drm", KERNEL=="card[0-9]", KERNELS=="'$DSI_DEVICE'", SYMLINK+="dri/by-path/platform-gpu-card", OPTIONS+="link_priority=100"'

die() { echo "error: $*" >&2; exit 1; }

apply() {
    udevadm control --reload
    udevadm trigger --action=change --subsystem-match=drm --settle
}

[[ $# -le 1 ]] || die "usage: sudo $0 [--uninstall]"
case "${1:-}" in
    ""|--uninstall) ;;
    *) die "usage: sudo $0 [--uninstall]" ;;
esac
[[ $EUID -eq 0 ]] || die "must run as root"

if [[ "${1:-}" == --uninstall ]]; then
    rm -f "$RULE_FILE"
    apply
    echo "Removed $RULE_FILE. Reboot to be sure $LINK is back to its default."
    exit 0
fi

dsi_cards=(/sys/bus/platform/devices/$DSI_DEVICE/drm/card[0-9])
[[ -e "${dsi_cards[0]}" ]] || die "no DRM card found for $DSI_DEVICE, not installing anything"
expected="/dev/dri/$(basename "${dsi_cards[0]}")"

echo "$RULE" > "$RULE_FILE"
chmod 0644 "$RULE_FILE"
echo "Installed $RULE_FILE"
apply

actual="$(readlink -f "$LINK" || true)"
[[ "$actual" == "$expected" ]] || die "$LINK points to '$actual', expected $expected"

echo "OK: $LINK -> $actual"
echo "Restart the dash with: sudo systemctl restart dash"
