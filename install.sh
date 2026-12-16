#!/bin/bash
#
# Build the dash and install its systemd service on this Pi.
#
# Only the dash itself: everything it relies on from the platform (gpsd and the receiver
# configuration, chrony, CAN interfaces, boot config) comes from the OS image, built from the
# cm5-dash-os repo (see PLATFORM.md there).
#
# Usage, as the user that owns this checkout (not root; it uses sudo where it needs to):
#   ./install.sh <config.json>
#   e.g. ./install.sh volvo.json
#
# Re-run it after pulling changes, or to switch config. It builds a RelWithDebInfo binary in
# build-release/ (separate from a Debug build/ used for development), installs it and its fonts
# under /opt/raydash, writes /etc/systemd/system/dash.service pointing at that binary and the
# given config, then enables and restarts the service.

set -euo pipefail

die() { echo "ERROR: $*" >&2; exit 1; }

[[ $# -eq 1 ]] || die "usage: $0 <config.json>"
[[ $EUID -ne 0 ]] || die "run as the user that owns the checkout, not root (it uses sudo itself)"

APP_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CONFIG="$(realpath -e -- "$1" 2>/dev/null)" || die "no such config: $1"
BUILD_DIR="${APP_DIR}/build-release"
PREFIX=/opt/raydash
SERVICE_USER="$(id -un)"

echo "Building in ${BUILD_DIR} ..."
mkdir -p "${BUILD_DIR}"
(
    cd "${BUILD_DIR}"
    bash "${APP_DIR}/configure_rpi_release.sh"
    make -j"$(nproc)" raydash
)

echo ""
echo "Installing to ${PREFIX} ..."
# Only the dash component: the submodules' own install rules (raylib headers etc.) aren't wanted.
sudo cmake --install "${BUILD_DIR}" --prefix "${PREFIX}" --component dash

echo ""
echo "Installing dash.service (user ${SERVICE_USER}, config ${CONFIG}) ..."
sed -e "s|@USER@|${SERVICE_USER}|g" \
    -e "s|@PREFIX@|${PREFIX}|g" \
    -e "s|@CONFIG@|${CONFIG}|g" \
    "${APP_DIR}/util/dash.service.in" | sudo tee /etc/systemd/system/dash.service > /dev/null

sudo systemctl daemon-reload
sudo systemctl enable dash.service
sudo systemctl restart dash.service

echo ""
echo "Done. 'systemctl status dash' / 'journalctl -u dash -f' to check on it."
